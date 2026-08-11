#include <boot/environment.h>

#include <utils/memutils.h>

#define BOOT_RESOURCE_CAPACITY 4096
#define BOOT_MAPPING_RANGE_CAPACITY 256

typedef enum boot_env_state {
	BOOT_ENV_EMPTY,
	BOOT_ENV_BUILDING,
	BOOT_ENV_FINALIZED,
	BOOT_ENV_FAILED,
} boot_env_state_t;

struct boot_query_scope {
	uint64_t generation;
	bool active;
};

typedef struct boot_environment {
	boot_env_state_t state;
	bool firmware_table_transaction_active;
	bool memory_transaction_active;
	bool page_allocator_transaction_active;
	bool memory_prepared;
	bool memory_consumed;
	bool bootstrap_mapping_published;
	bool canonical_mapping_complete;
	bool manageable_memory_complete;
	bool firmware_tables_consumed;
	bool allocations_sealed;
	bool completion_transaction_active;
	uint64_t generation;
	uint64_t provider_milestones;
	uint64_t completed_handoffs;
	uint64_t provider_capabilities;
	uint64_t architecture_prerequisites;
	boot_env_requirements_t requirements;
	uint64_t next_resource_id;
	size_t resource_count;
	boot_resource_record_t resources[BOOT_RESOURCE_CAPACITY];
	boot_query_scope_t firmware_table_scope;
	boot_query_scope_t memory_scope;
	size_t bootstrap_mapping_count;
	boot_mapping_range_t bootstrap_mapping[BOOT_MAPPING_RANGE_CAPACITY];
	uintptr_t kernel_image_start;
	uint64_t kernel_image_page_count;
	const char *command_line;
	size_t command_line_length;
	boot_payload_view_t boot_payload;
	boot_payload_view_t runtime_payload;
	boot_firmware_table_kind_t firmware_table_kind;
	boot_firmware_table_view_t firmware_table;
	const boot_env_provider_ops_t *provider_ops;
	const boot_page_allocator_ops_t *page_allocator_ops;
	union {
		max_align_t alignment;
		uint8_t bytes[BOOT_ENV_PROVIDER_PRIVATE_CAPACITY];
	} provider_storage;
} boot_environment_t;

static boot_environment_t g_boot_environment;

static bool boot_env_scope_valid(const boot_query_scope_t *scope) {
	return scope && scope->active
		&& scope->generation == g_boot_environment.generation
		&& g_boot_environment.state == BOOT_ENV_BUILDING
		&& g_boot_environment.firmware_table_transaction_active;
}

static int boot_env_find_firmware_table(boot_query_scope_t *scope,
		boot_firmware_table_kind_t kind,
		boot_firmware_table_view_t *out_view) {
	if(!boot_env_scope_valid(scope) || !out_view) return -EPERM;
	if(kind != g_boot_environment.firmware_table_kind) return -ENOENT;
	if(!g_boot_environment.firmware_table.bytes) return -ENOENT;
	*out_view = g_boot_environment.firmware_table;
	return 0;
}

static const boot_firmware_table_query_ops_t g_firmware_table_queries = {
	.find = boot_env_find_firmware_table,
};

typedef struct boot_memory_split_context {
	boot_memory_entry_callback_t callback;
	void *callback_private;
	boot_memory_entry_t pending;
	bool pending_valid;
} boot_memory_split_context_t;

static int boot_env_flush_split_memory(boot_memory_split_context_t *context) {
	if(!context->pending_valid) return 0;
	int ret = context->callback(context->callback_private, &context->pending);
	if(ret == 0) context->pending_valid = false;
	return ret;
}

static int boot_env_emit_split_memory(void *private,
		const boot_memory_entry_t *entry) {
	boot_memory_split_context_t *context = private;
	if(entry->page_count == 0
			|| entry->page_count > (UINTPTR_MAX >> MEM_4KSHIFT))
		return -EINVAL;
	uintptr_t entry_bytes = (uintptr_t)entry->page_count << MEM_4KSHIFT;
	if(entry->physical_start > UINTPTR_MAX - entry_bytes) return -EOVERFLOW;
	uintptr_t entry_end = entry->physical_start + entry_bytes;
	uintptr_t current = entry->physical_start;
	while(current < entry_end) {
		uintptr_t next = entry_end;
		bool mapped = false;
		bool owned = false;
		for(size_t i = 0; i < g_boot_environment.bootstrap_mapping_count; ++i) {
			const boot_mapping_range_t *range =
				&g_boot_environment.bootstrap_mapping[i];
			uintptr_t range_bytes = (uintptr_t)range->page_count << MEM_4KSHIFT;
			uintptr_t range_end = range->physical_start + range_bytes;
			if(current >= range->physical_start && current < range_end) {
				mapped = true;
				if(range_end < next) next = range_end;
				break;
			}
			if(range->physical_start > current && range->physical_start < next)
				next = range->physical_start;
		}
		for(size_t i = 0; i < g_boot_environment.resource_count; ++i) {
			const boot_resource_record_t *record =
				&g_boot_environment.resources[i];
			uintptr_t resource_bytes =
				(uintptr_t)record->page_count << MEM_4KSHIFT;
			uintptr_t resource_end = record->physical_start + resource_bytes;
			if(current >= record->physical_start && current < resource_end) {
				owned = true;
				if(resource_end < next) next = resource_end;
				break;
			}
			if(record->physical_start > current
					&& record->physical_start < next)
				next = record->physical_start;
		}
		if(next <= current) return -EOVERFLOW;
		boot_memory_entry_t part = *entry;
		part.physical_start = current;
		part.page_count = (next - current) >> MEM_4KSHIFT;
		if(mapped) part.attributes |= BOOT_MEMORY_BOOTSTRAP_MAPPED;
		else part.attributes &= ~BOOT_MEMORY_BOOTSTRAP_MAPPED;
		if(owned) {
			part.owner = BOOT_MEMORY_OWNER_KERNEL;
			part.attributes &= ~BOOT_MEMORY_MANAGEABLE;
		}
		int ret = 0;
		if(context->pending_valid) {
			uintptr_t pending_bytes =
				(uintptr_t)context->pending.page_count << MEM_4KSHIFT;
			uintptr_t pending_end = context->pending.physical_start + pending_bytes;
			if(pending_end == part.physical_start
					&& context->pending.kind == part.kind
					&& context->pending.owner == part.owner
					&& context->pending.attributes == part.attributes)
				context->pending.page_count += part.page_count;
			else {
				ret = boot_env_flush_split_memory(context);
				if(ret == 0) {
					context->pending = part;
					context->pending_valid = true;
				}
			}
		} else {
			context->pending = part;
			context->pending_valid = true;
		}
		if(ret != 0) return ret;
		current = next;
	}
	return 0;
}

static int boot_env_memory_for_each(boot_query_scope_t *scope,
		boot_memory_entry_callback_t callback, void *callback_private) {
	if(!scope || !scope->active || !callback
			|| scope->generation != g_boot_environment.generation
			|| g_boot_environment.state != BOOT_ENV_BUILDING
			|| !g_boot_environment.memory_transaction_active
		|| !g_boot_environment.memory_prepared)
		return -EPERM;
	if(!g_boot_environment.allocations_sealed) return -EPERM;
	if(!g_boot_environment.bootstrap_mapping_published) return -EPERM;
	/* Split provider entries at mapping boundaries so each output has one
	 * unambiguous bootstrap addressability fact. */
	boot_memory_split_context_t split = {
		.callback = callback,
		.callback_private = callback_private,
	};
	int ret = g_boot_environment.provider_ops->for_each_memory(
		g_boot_environment.provider_storage.bytes, boot_env_emit_split_memory,
		&split);
	return ret != 0 ? ret : boot_env_flush_split_memory(&split);
}

static const boot_memory_query_ops_t g_memory_queries = {
	.for_each = boot_env_memory_for_each,
};

static int boot_env_requirements_validate(const boot_env_begin_input_t *input) {
	const boot_env_requirements_t *requirements = &input->requirements;
	uint64_t classified = requirements->hard_required_handoffs
		| requirements->optional_handoffs
		| requirements->policy_skipped_handoffs;
	if((requirements->required_provider_milestones
			& ~BOOT_ENV_PROVIDER_MILESTONE_MASK)
			|| (classified & ~BOOT_ENV_HANDOFF_MASK)
			|| (input->provider_capabilities
				& ~BOOT_ENV_PROVIDER_MILESTONE_MASK)
			|| (input->architecture_prerequisites
				& ~input->architecture_prerequisite_mask)
			|| (requirements->required_architecture_prerequisites
				& ~input->architecture_prerequisite_mask))
		return -EINVAL;
	if((requirements->hard_required_handoffs
			& requirements->optional_handoffs)
			|| (requirements->hard_required_handoffs
				& requirements->policy_skipped_handoffs)
			|| (requirements->optional_handoffs
				& requirements->policy_skipped_handoffs))
		return -EINVAL;
	if(requirements->optional_absent_allowed
			& ~requirements->optional_handoffs)
		return -EINVAL;
	if(requirements->required_provider_milestones == 0
			|| requirements->hard_required_handoffs == 0)
		return -EINVAL;
	if((input->provider_capabilities
			& requirements->required_provider_milestones)
			!= requirements->required_provider_milestones
			|| (input->architecture_prerequisites
				& requirements->required_architecture_prerequisites)
				!= requirements->required_architecture_prerequisites)
		return -ENOTSUP;
	return 0;
}

static bool boot_env_payload_tuple_valid(const void *bytes, size_t byte_length,
		uintptr_t physical_start, uint64_t page_count) {
	if(!bytes && byte_length == 0 && physical_start == 0 && page_count == 0)
		return true;
	if(!bytes || byte_length == 0 || physical_start == 0 || page_count == 0
			|| ((uintptr_t)bytes & MEM_4KMASK) != 0
			|| (physical_start & MEM_4KMASK) != 0
			|| page_count > (SIZE_MAX >> MEM_4KSHIFT))
		return false;
	return byte_length <= ((size_t)page_count << MEM_4KSHIFT);
}

static int boot_env_resource_append(boot_environment_t *environment,
		uintptr_t physical_start, uint64_t page_count,
		boot_resource_kind_t kind,
		boot_resource_reclaim_policy_t reclaim_policy,
		uint64_t *out_resource_id) {
	if(!environment || (physical_start & MEM_4KMASK) != 0 || page_count == 0
			|| page_count > (UINTPTR_MAX >> MEM_4KSHIFT))
		return -EINVAL;
	uintptr_t byte_length = (uintptr_t)page_count << MEM_4KSHIFT;
	if(physical_start > UINTPTR_MAX - byte_length) return -EOVERFLOW;
	uintptr_t physical_end = physical_start + byte_length;
	if(kind > BOOT_RESOURCE_KIND_MAX
			|| reclaim_policy > BOOT_RESOURCE_AFTER_SECONDARY_PROCESSOR_STARTUP)
		return -EINVAL;
	if(environment->resource_count >= BOOT_RESOURCE_CAPACITY) return -ENOSPC;
	for(size_t i = 0; i < environment->resource_count; ++i) {
		const boot_resource_record_t *record = &environment->resources[i];
		uintptr_t record_length = (uintptr_t)record->page_count << MEM_4KSHIFT;
		uintptr_t record_end = record->physical_start + record_length;
		if(physical_start < record_end && physical_end > record->physical_start)
			return -EEXIST;
	}
	uint64_t resource_id = environment->next_resource_id++;
	if(resource_id == 0) return -EOVERFLOW;
	environment->resources[environment->resource_count++] =
		(boot_resource_record_t) {
			.resource_id = resource_id,
			.physical_start = physical_start,
			.page_count = page_count,
			.kind = kind,
			.reclaim_policy = reclaim_policy,
		};
	if(out_resource_id) *out_resource_id = resource_id;
	return 0;
}

int boot_env_begin(const boot_env_begin_input_t *input) {
	if(!input || g_boot_environment.state != BOOT_ENV_EMPTY)
		return -EINVAL;
	if((input->kernel_image_start & MEM_4KMASK) != 0
			|| input->kernel_image_page_count == 0
			|| !input->command_line
			|| input->command_line[ input->command_line_length ] != 0
			|| !boot_env_payload_tuple_valid(input->boot_payload,
				input->boot_payload_length, input->boot_payload_physical,
				input->boot_payload_page_count)
			|| !boot_env_payload_tuple_valid(input->runtime_payload,
				input->runtime_payload_length, input->runtime_payload_physical,
				input->runtime_payload_page_count)
			|| !input->firmware_table || input->firmware_table_length == 0
			|| !input->provider_ops
			|| !input->provider_ops->prepare_memory
			|| !input->provider_ops->for_each_memory
			|| !input->page_allocator_ops
			|| !input->page_allocator_ops->allocate_below
			|| !input->page_allocator_ops->allocate_at
			|| !input->provider_private
			|| input->provider_private_size == 0
			|| input->provider_private_size > BOOT_ENV_PROVIDER_PRIVATE_CAPACITY
			|| (input->firmware_table_physical & MEM_4KMASK)
				!= ((uintptr_t)input->firmware_table & MEM_4KMASK))
		return -EINVAL;
	int ret = boot_env_requirements_validate(input);
	if(ret != 0) return ret;

	boot_environment_t *environment = &g_boot_environment;
	memset(environment, 0, sizeof(*environment));
	environment->generation = 1;
	environment->next_resource_id = 1;
	environment->provider_milestones = BOOT_ENV_MILESTONE_PROVIDER_READY;
	environment->provider_capabilities = input->provider_capabilities;
	environment->architecture_prerequisites = input->architecture_prerequisites;
	environment->requirements = input->requirements;
	environment->kernel_image_start = input->kernel_image_start;
	environment->kernel_image_page_count = input->kernel_image_page_count;
	environment->command_line = input->command_line;
	environment->command_line_length = input->command_line_length;
	environment->boot_payload = (boot_payload_view_t) {
		.physical_start = input->boot_payload_physical,
		.byte_length = input->boot_payload_length,
		.page_count = input->boot_payload_page_count,
	};
	environment->runtime_payload = (boot_payload_view_t) {
		.physical_start = input->runtime_payload_physical,
		.byte_length = input->runtime_payload_length,
		.page_count = input->runtime_payload_page_count,
	};
	environment->firmware_table_kind = input->firmware_table_kind;
	environment->firmware_table = (boot_firmware_table_view_t) {
		.bytes = input->firmware_table,
		.physical_start = input->firmware_table_physical,
		.byte_length = input->firmware_table_length,
		.lifetime = BOOT_VIEW_PERSISTENT,
	};
	environment->provider_ops = input->provider_ops;
	environment->page_allocator_ops = input->page_allocator_ops;
	memcpy(environment->provider_storage.bytes, input->provider_private,
		input->provider_private_size);
	ret = boot_env_resource_append(environment, input->kernel_image_start,
		input->kernel_image_page_count, BOOT_RESOURCE_KERNEL_IMAGE,
		BOOT_RESOURCE_NEVER_RECLAIM, NULL);
	if(ret == 0 && input->command_line_page_count != 0)
		ret = boot_env_resource_append(environment,
			input->command_line_physical, input->command_line_page_count,
			BOOT_RESOURCE_COMMAND_LINE, BOOT_RESOURCE_NEVER_RECLAIM, NULL);
	if(ret == 0 && input->boot_payload_page_count != 0)
		ret = boot_env_resource_append(environment, input->boot_payload_physical,
			input->boot_payload_page_count, BOOT_RESOURCE_BOOT_PAYLOAD,
			BOOT_RESOURCE_NEVER_RECLAIM, NULL);
	if(ret == 0 && input->runtime_payload_page_count != 0)
		ret = boot_env_resource_append(environment,
			input->runtime_payload_physical, input->runtime_payload_page_count,
			BOOT_RESOURCE_RUNTIME_PAYLOAD, BOOT_RESOURCE_NEVER_RECLAIM, NULL);
	if(ret == 0)
		ret = boot_env_resource_append(environment,
			input->firmware_table_physical,
			input->firmware_table_page_count, BOOT_RESOURCE_FIRMWARE_TABLE,
			BOOT_RESOURCE_NEVER_RECLAIM, NULL);
	if(ret == 0)
		ret = boot_env_resource_append(environment,
			input->final_memory_map_physical,
			input->final_memory_map_page_count,
			BOOT_RESOURCE_FINAL_MEMORY_MAP,
			BOOT_RESOURCE_NEVER_RECLAIM, NULL);
	if(ret != 0) {
		memset(environment, 0, sizeof(*environment));
		return ret;
	}
	environment->state = BOOT_ENV_BUILDING;
	return 0;
}

int boot_env_publish_bootstrap_mapping(const boot_mapping_range_t *ranges,
		size_t range_count) {
	if(g_boot_environment.state != BOOT_ENV_BUILDING
			|| g_boot_environment.bootstrap_mapping_published
			|| g_boot_environment.allocations_sealed
			|| !ranges || range_count == 0
			|| range_count > BOOT_MAPPING_RANGE_CAPACITY)
		return -EINVAL;
	for(size_t i = 0; i < range_count; ++i) {
		const boot_mapping_range_t *range = &ranges[i];
		if(range->physical_start & MEM_4KMASK || range->page_count == 0
				|| range->page_count > (UINTPTR_MAX >> MEM_4KSHIFT))
			return -EINVAL;
		uintptr_t bytes = (uintptr_t)range->page_count << MEM_4KSHIFT;
		if(range->physical_start > UINTPTR_MAX - bytes) return -EOVERFLOW;
		if(i != 0) {
			const boot_mapping_range_t *previous = &ranges[i - 1];
			uintptr_t previous_end = previous->physical_start
				+ ((uintptr_t)previous->page_count << MEM_4KSHIFT);
			if(previous_end > range->physical_start) return -EEXIST;
		}
		g_boot_environment.bootstrap_mapping[i] = *range;
	}
	g_boot_environment.bootstrap_mapping_count = range_count;
	g_boot_environment.bootstrap_mapping_published = true;
	return 0;
}

const char *boot_env_command_line(size_t *out_length) {
	if(g_boot_environment.state != BOOT_ENV_BUILDING) return NULL;
	if(out_length) *out_length = g_boot_environment.command_line_length;
	return g_boot_environment.command_line;
}

int boot_env_boot_payload_view(boot_payload_view_t *out_view) {
	if(!out_view) return -EINVAL;
	if(g_boot_environment.state != BOOT_ENV_BUILDING) return -EPERM;
	*out_view = g_boot_environment.boot_payload;
	return 0;
}

int boot_env_runtime_payload_view(boot_payload_view_t *out_view) {
	if(!out_view) return -EINVAL;
	if(g_boot_environment.state != BOOT_ENV_BUILDING) return -EPERM;
	*out_view = g_boot_environment.runtime_payload;
	return 0;
}

int boot_env_with_firmware_tables(boot_firmware_table_consumer_t consume,
		void *consumer_private) {
	if(!consume || g_boot_environment.state != BOOT_ENV_BUILDING)
		return -EINVAL;
	if(g_boot_environment.firmware_table_transaction_active
			|| g_boot_environment.firmware_tables_consumed)
		return -EBUSY;

	g_boot_environment.firmware_table_scope = (boot_query_scope_t) {
		.generation = g_boot_environment.generation,
		.active = true,
	};
	g_boot_environment.firmware_table_transaction_active = true;
	int ret = consume(consumer_private, &g_firmware_table_queries,
		&g_boot_environment.firmware_table_scope);
	g_boot_environment.firmware_table_scope.active = false;
	g_boot_environment.firmware_table_transaction_active = false;
	if(ret != 0) g_boot_environment.state = BOOT_ENV_FAILED;
	else {
		g_boot_environment.firmware_tables_consumed = true;
		g_boot_environment.completed_handoffs |=
			BOOT_ENV_HANDOFF_FIRMWARE_TABLES_CONSUMED;
	}
	return ret;
}

int boot_env_with_memory_entries(boot_memory_consumer_t consume,
		void *consumer_private) {
	if(!consume || g_boot_environment.state != BOOT_ENV_BUILDING)
		return -EINVAL;
	if(g_boot_environment.memory_transaction_active
			|| g_boot_environment.memory_consumed)
		return -EBUSY;
	if(!g_boot_environment.memory_prepared) {
		int ret = g_boot_environment.provider_ops->prepare_memory(
			g_boot_environment.provider_storage.bytes);
		if(ret != 0) {
			g_boot_environment.state = BOOT_ENV_FAILED;
			return ret;
		}
		g_boot_environment.memory_prepared = true;
	}

	g_boot_environment.memory_scope = (boot_query_scope_t) {
		.generation = g_boot_environment.generation,
		.active = true,
	};
	g_boot_environment.memory_transaction_active = true;
	int ret = consume(consumer_private, &g_memory_queries,
		&g_boot_environment.memory_scope);
	g_boot_environment.memory_scope.active = false;
	g_boot_environment.memory_transaction_active = false;
	if(ret != 0) g_boot_environment.state = BOOT_ENV_FAILED;
	else {
		g_boot_environment.memory_consumed = true;
		g_boot_environment.completed_handoffs |=
			BOOT_ENV_HANDOFF_MEMORY_BOOTSTRAP_READY;
	}
	return ret;
}

int boot_env_with_page_allocator(boot_page_allocator_consumer_t consume,
		void *consumer_private) {
	if(!consume || g_boot_environment.state != BOOT_ENV_BUILDING
			|| g_boot_environment.allocations_sealed)
		return -EPERM;
	if(g_boot_environment.page_allocator_transaction_active) return -EBUSY;
	g_boot_environment.page_allocator_transaction_active = true;
	int ret = consume(consumer_private, g_boot_environment.page_allocator_ops,
		g_boot_environment.provider_storage.bytes);
	g_boot_environment.page_allocator_transaction_active = false;
	return ret;
}

static int boot_env_complete_transaction(uint64_t prerequisite,
		uint64_t handoff, boot_completion_consumer_t complete,
		void *consumer_private) {
	if(g_boot_environment.state != BOOT_ENV_BUILDING
			|| !complete || g_boot_environment.completion_transaction_active
			|| (g_boot_environment.completed_handoffs & handoff)
			|| (g_boot_environment.completed_handoffs & prerequisite)
				!= prerequisite)
		return -EINVAL;
	if(handoff == BOOT_ENV_HANDOFF_BOOTSTRAP_ADDRESS_SPACE
			&& !g_boot_environment.bootstrap_mapping_published)
		return -EINVAL;
	g_boot_environment.completion_transaction_active = true;
	int ret = complete(consumer_private);
	g_boot_environment.completion_transaction_active = false;
	if(ret != 0) {
		g_boot_environment.state = BOOT_ENV_FAILED;
		return ret;
	}
	g_boot_environment.completed_handoffs |= handoff;
	return 0;
}

int boot_env_complete_bootstrap_address_space(
		boot_completion_consumer_t complete, void *consumer_private) {
	return boot_env_complete_transaction(0,
		BOOT_ENV_HANDOFF_BOOTSTRAP_ADDRESS_SPACE, complete, consumer_private);
}

int boot_env_complete_canonical_physical_mapping(
		boot_completion_consumer_t complete, void *consumer_private) {
	return boot_env_complete_transaction(
		BOOT_ENV_HANDOFF_MEMORY_BOOTSTRAP_READY,
		BOOT_ENV_HANDOFF_FINAL_DIRECT_MAP_READY, complete, consumer_private);
}

int boot_env_complete_all_manageable_memory(
		boot_completion_consumer_t complete, void *consumer_private) {
	return boot_env_complete_transaction(
		BOOT_ENV_HANDOFF_FINAL_DIRECT_MAP_READY,
		BOOT_ENV_HANDOFF_MEMORY_FULLY_PUBLISHED, complete, consumer_private);
}

int boot_env_complete_deferred_reclaim(
		boot_completion_consumer_t complete, void *consumer_private) {
	return boot_env_complete_transaction(
		BOOT_ENV_HANDOFF_MEMORY_FULLY_PUBLISHED,
		BOOT_ENV_HANDOFF_DEFERRED_RECLAIM_COMPLETE,
		complete, consumer_private);
}

int boot_env_finalize(void) {
	if(g_boot_environment.state != BOOT_ENV_BUILDING
			|| g_boot_environment.firmware_table_transaction_active
			|| g_boot_environment.memory_transaction_active
			|| g_boot_environment.page_allocator_transaction_active
			|| g_boot_environment.completion_transaction_active
			|| !g_boot_environment.allocations_sealed
			|| g_boot_environment.resource_count == 0
			|| (g_boot_environment.provider_milestones
				& g_boot_environment.requirements.required_provider_milestones)
				!= g_boot_environment.requirements.required_provider_milestones
			|| (g_boot_environment.completed_handoffs
				& g_boot_environment.requirements.hard_required_handoffs)
				!= g_boot_environment.requirements.hard_required_handoffs)
		return -EINVAL;
	for(size_t i = 0; i < g_boot_environment.resource_count; ++i) {
		const boot_resource_record_t *record =
			&g_boot_environment.resources[i];
		if(record->resource_id == 0 || record->page_count == 0
				|| (record->physical_start & MEM_4KMASK) != 0)
			return -EINVAL;
	}
	g_boot_environment.state = BOOT_ENV_FINALIZED;
	return 0;
}

int boot_env_resource_register(uintptr_t physical_start, uint64_t page_count,
		boot_resource_kind_t kind,
		boot_resource_reclaim_policy_t reclaim_policy,
		uint64_t *out_resource_id) {
	if(g_boot_environment.state != BOOT_ENV_BUILDING
			|| g_boot_environment.allocations_sealed)
		return -EPERM;
	int ret = boot_env_resource_append(&g_boot_environment, physical_start,
		page_count, kind, reclaim_policy, out_resource_id);
	if(ret != 0) g_boot_environment.state = BOOT_ENV_FAILED;
	return ret;
}

int boot_env_seal_allocations(void) {
	if(g_boot_environment.state != BOOT_ENV_BUILDING
			|| g_boot_environment.allocations_sealed)
		return -EINVAL;
	g_boot_environment.allocations_sealed = true;
	g_boot_environment.provider_milestones |=
		BOOT_ENV_MILESTONE_ALLOCATION_SEALED;
	return 0;
}

int boot_env_provider_milestone_complete(uint64_t milestone) {
	if(g_boot_environment.state != BOOT_ENV_BUILDING || milestone == 0
			|| (milestone & ~BOOT_ENV_PROVIDER_MILESTONE_MASK)
			|| (milestone & BOOT_ENV_MILESTONE_PROVIDER_READY)
			|| (milestone & BOOT_ENV_MILESTONE_ALLOCATION_SEALED)
			|| (milestone & ~g_boot_environment.provider_capabilities)
			|| (g_boot_environment.provider_milestones & milestone))
		return -EINVAL;
	g_boot_environment.provider_milestones |= milestone;
	return 0;
}

bool boot_env_allocations_sealed(void) {
	return g_boot_environment.allocations_sealed;
}

const boot_resource_record_t *boot_env_resource_find(uint64_t resource_id) {
	if(resource_id == 0) return NULL;
	for(size_t i = 0; i < g_boot_environment.resource_count; ++i)
		if(g_boot_environment.resources[i].resource_id == resource_id)
			return &g_boot_environment.resources[i];
	return NULL;
}

const boot_resource_record_t *boot_env_resource_find_kind(
		boot_resource_kind_t kind) {
	for(size_t i = 0; i < g_boot_environment.resource_count; ++i)
		if(g_boot_environment.resources[i].kind == kind
				&& !g_boot_environment.resources[i].released)
			return &g_boot_environment.resources[i];
	return NULL;
}

static boot_resource_record_t *boot_env_resource_find_mutable(
		uint64_t resource_id) {
	return (boot_resource_record_t *)boot_env_resource_find(resource_id);
}

static bool boot_resource_stage_allows(
		const boot_resource_record_t *record,
		boot_resource_release_stage_t stage) {
	if(!record || stage > BOOT_RESOURCE_RELEASE_SECONDARY_PROCESSOR_STARTUP)
		return false;
	if(record->reclaim_policy == BOOT_RESOURCE_AFTER_BOOT_ENV_FINALIZE)
		return stage >= BOOT_RESOURCE_RELEASE_BOOT_ENV_FINALIZED;
	if(record->reclaim_policy
			== BOOT_RESOURCE_AFTER_SECONDARY_PROCESSOR_STARTUP)
		return stage >= BOOT_RESOURCE_RELEASE_SECONDARY_PROCESSOR_STARTUP;
	return false;
}

int boot_resource_release(uint64_t resource_id,
		boot_resource_release_stage_t stage) {
	if(g_boot_environment.state != BOOT_ENV_FINALIZED) return -EPERM;
	boot_resource_record_t *record = boot_env_resource_find_mutable(resource_id);
	if(!record || record->released || !boot_resource_stage_allows(record, stage))
		return -EINVAL;
	record->released = true;
	return 0;
}

int boot_resource_promote_never_reclaim(uint64_t resource_id,
		boot_resource_release_stage_t stage) {
	if(g_boot_environment.state != BOOT_ENV_FINALIZED) return -EPERM;
	boot_resource_record_t *record = boot_env_resource_find_mutable(resource_id);
	if(!record || record->released || !boot_resource_stage_allows(record, stage))
		return -EINVAL;
	record->reclaim_policy = BOOT_RESOURCE_NEVER_RECLAIM;
	return 0;
}

#ifdef ZERO_HOST_TEST
void boot_env_test_reset(void) {
	memset(&g_boot_environment, 0, sizeof(g_boot_environment));
}

int boot_env_test_find_firmware_table(boot_query_scope_t *scope,
		boot_firmware_table_kind_t kind,
		boot_firmware_table_view_t *out_view) {
	return boot_env_find_firmware_table(scope, kind, out_view);
}

int boot_env_test_for_each_memory(boot_query_scope_t *scope,
		boot_memory_entry_callback_t callback, void *callback_private) {
	return boot_env_memory_for_each(scope, callback, callback_private);
}

size_t boot_env_test_resource_count(void) {
	return g_boot_environment.resource_count;
}

const boot_resource_record_t *boot_env_test_resource(size_t index) {
	if(index >= g_boot_environment.resource_count) return NULL;
	return &g_boot_environment.resources[index];
}
#endif
