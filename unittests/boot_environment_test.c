#include <boot/environment.h>

#include "test.h"

typedef struct boot_env_test_context {
	const char *expected_command_line;
	const void *expected_rsdp;
	boot_query_scope_t *saved_scope;
	int nested_result;
	boot_query_scope_t *saved_memory_scope;
	int memory_entries;
	int nested_allocator_result;
	int mapped_entries;
	int unmapped_entries;
	int owned_entries;
} boot_env_test_context_t;

static int prepare_calls;
#define PROVIDER_PRIVATE_MAGIC 0x42544f4f54454e56ULL

static int prepare_memory(void *provider_private) {
	if(*(const uint64_t *)provider_private != PROVIDER_PRIVATE_MAGIC)
		return -EINVAL;
	prepare_calls++;
	return 0;
}

static int for_each_memory(void *provider_private,
		boot_memory_entry_callback_t callback, void *callback_private) {
	if(*(const uint64_t *)provider_private != PROVIDER_PRIVATE_MAGIC)
		return -EINVAL;
	boot_memory_entry_t entry = {
		.physical_start = 0x200000,
		.page_count = 16,
		.kind = BOOT_MEMORY_RAM,
		.attributes = BOOT_MEMORY_MANAGEABLE,
	};
	return callback(callback_private, &entry);
}

static const boot_env_provider_ops_t provider_ops = {
	.prepare_memory = prepare_memory,
	.for_each_memory = for_each_memory,
};

static int allocate_below(void *allocator_private, uintptr_t max_address,
		uint64_t page_count, boot_resource_kind_t kind,
		boot_resource_reclaim_policy_t reclaim_policy,
		uintptr_t *out_physical) {
	if(*(const uint64_t *)allocator_private != PROVIDER_PRIVATE_MAGIC)
		return -EINVAL;
	(void)page_count;
	(void)kind;
	(void)reclaim_policy;
	*out_physical = max_address & ~MEM_4KMASK;
	return 0;
}

static int allocate_at(void *allocator_private, uintptr_t physical_start,
		uint64_t page_count, boot_resource_kind_t kind,
		boot_resource_reclaim_policy_t reclaim_policy) {
	if(*(const uint64_t *)allocator_private != PROVIDER_PRIVATE_MAGIC)
		return -EINVAL;
	(void)physical_start;
	(void)page_count;
	(void)kind;
	(void)reclaim_policy;
	return 0;
}

static const boot_page_allocator_ops_t page_allocator_ops = {
	.allocate_below = allocate_below,
	.allocate_at = allocate_at,
};

static int nested_page_allocator_consumer(void *consumer_private,
		const boot_page_allocator_ops_t *allocator,
		void *allocator_private) {
	(void)consumer_private;
	(void)allocator;
	(void)allocator_private;
	return 0;
}

static int page_allocator_consumer(void *consumer_private,
		const boot_page_allocator_ops_t *allocator,
		void *allocator_private) {
	boot_env_test_context_t *context = consumer_private;
	context->nested_allocator_result = boot_env_with_page_allocator(
		nested_page_allocator_consumer, NULL);
	return allocator->allocate_at(allocator_private, 0x8000, 1,
		BOOT_RESOURCE_PAGE_TABLE, BOOT_RESOURCE_NEVER_RECLAIM);
}

static int count_memory_entry(void *callback_private,
		const boot_memory_entry_t *entry) {
	boot_env_test_context_t *context = callback_private;
	if(entry->kind != BOOT_MEMORY_RAM)
		return -EINVAL;
	context->memory_entries++;
	if(entry->attributes & BOOT_MEMORY_BOOTSTRAP_MAPPED)
		context->mapped_entries++;
	else
		context->unmapped_entries++;
	if(entry->owner == BOOT_MEMORY_OWNER_KERNEL
			&& !(entry->attributes & BOOT_MEMORY_MANAGEABLE))
		context->owned_entries++;
	return 0;
}

static int memory_consumer(void *consumer_private,
		const boot_memory_query_ops_t *queries,
		boot_query_scope_t *scope) {
	boot_env_test_context_t *context = consumer_private;
	context->saved_memory_scope = scope;
	return queries->for_each(scope, count_memory_entry, context);
}

static int complete_success(void *consumer_private) {
	int *calls = consumer_private;
	(*calls)++;
	return 0;
}

static int nested_consumer(void *consumer_private,
		const boot_firmware_table_query_ops_t *queries,
		boot_query_scope_t *scope) {
	(void)consumer_private;
	(void)queries;
	(void)scope;
	return 0;
}

static int firmware_table_consumer(void *consumer_private,
		const boot_firmware_table_query_ops_t *queries,
		boot_query_scope_t *scope) {
	boot_env_test_context_t *context = consumer_private;
	boot_firmware_table_view_t view;
	if(queries->find(scope, BOOT_FIRMWARE_TABLE_ACPI_RSDP, &view) != 0)
		return -EINVAL;
	if(view.bytes != context->expected_rsdp || view.byte_length != 36
			|| view.lifetime != BOOT_VIEW_PERSISTENT)
		return -EINVAL;
	context->saved_scope = scope;
	context->nested_result = boot_env_with_firmware_tables(nested_consumer,
		NULL);
	return 0;
}

bool boot_env_test(void) {
	boot_env_test_reset();
	static const char command_line[MEM_4K] __attribute__((aligned(MEM_4K))) =
		"debug";
	static const uint8_t rsdp[MEM_4K] __attribute__((aligned(MEM_4K))) = {0};
	static const uint8_t manifest[MEM_4K] __attribute__((aligned(MEM_4K))) = {0};
	static const uint8_t runtime_payload[MEM_4K]
		__attribute__((aligned(MEM_4K))) = {0};
	uint64_t provider_private = PROVIDER_PRIVATE_MAGIC;
	boot_env_begin_input_t input = {
		.kernel_image_start = 0x100000,
		.kernel_image_page_count = 16,
		.command_line = command_line,
		.command_line_length = 5,
		.command_line_physical = (uintptr_t)command_line,
		.command_line_page_count = 1,
		.boot_payload = manifest,
		.boot_payload_length = 17,
		.boot_payload_physical = 0x500000,
		.boot_payload_page_count = 1,
		.runtime_payload = runtime_payload,
		.runtime_payload_length = 33,
		.runtime_payload_physical = 0x501000,
		.runtime_payload_page_count = 1,
		.firmware_table_kind = BOOT_FIRMWARE_TABLE_ACPI_RSDP,
		.firmware_table = rsdp,
		.firmware_table_physical = (uintptr_t)rsdp,
		.firmware_table_length = 36,
		.firmware_table_page_count = 1,
		.final_memory_map_physical = 0x400000,
		.final_memory_map_page_count = 1,
		.requirements = {
			.required_provider_milestones =
				X86_UEFI_MANDATORY_PROVIDER_MILESTONES,
			.required_architecture_prerequisites =
				X86_UEFI_MANDATORY_ARCH_PREREQUISITES,
			.hard_required_handoffs = X86_UEFI_MANDATORY_HANDOFFS,
		},
		.provider_capabilities = X86_UEFI_MANDATORY_PROVIDER_MILESTONES,
		.architecture_prerequisites =
			X86_UEFI_MANDATORY_ARCH_PREREQUISITES,
		.architecture_prerequisite_mask = X86_BOOT_ENV_ARCH_PREREQUISITE_MASK,
		.provider_ops = &provider_ops,
		.provider_private = &provider_private,
		.provider_private_size = sizeof(provider_private),
		.page_allocator_ops = &page_allocator_ops,
	};
	boot_env_begin_input_t empty_payloads = input;
	empty_payloads.boot_payload = NULL;
	empty_payloads.boot_payload_length = 0;
	empty_payloads.boot_payload_physical = 0;
	empty_payloads.boot_payload_page_count = 0;
	empty_payloads.runtime_payload = NULL;
	empty_payloads.runtime_payload_length = 0;
	empty_payloads.runtime_payload_physical = 0;
	empty_payloads.runtime_payload_page_count = 0;
	TEST_CHECK(boot_env_begin(&empty_payloads) == 0);
	boot_payload_view_t empty_view = { .physical_start = 1 };
	TEST_CHECK(boot_env_boot_payload_view(&empty_view) == 0);
	TEST_CHECK(empty_view.physical_start == 0 && empty_view.byte_length == 0
		&& empty_view.page_count == 0);
	TEST_CHECK(boot_env_runtime_payload_view(&empty_view) == 0);
	TEST_CHECK(empty_view.physical_start == 0 && empty_view.byte_length == 0
		&& empty_view.page_count == 0);
	TEST_CHECK(boot_env_resource_find_kind(BOOT_RESOURCE_BOOT_PAYLOAD) == NULL);
	TEST_CHECK(boot_env_resource_find_kind(BOOT_RESOURCE_RUNTIME_PAYLOAD) == NULL);
	boot_env_test_reset();
	boot_env_begin_input_t partial_payload = input;
	partial_payload.runtime_payload_length = 0;
	TEST_CHECK(boot_env_begin(&partial_payload) == -EINVAL);
	boot_env_test_reset();
	partial_payload = input;
	partial_payload.runtime_payload = NULL;
	TEST_CHECK(boot_env_begin(&partial_payload) == -EINVAL);
	boot_env_test_reset();
	partial_payload = input;
	partial_payload.runtime_payload_physical = 0;
	TEST_CHECK(boot_env_begin(&partial_payload) == -EINVAL);
	boot_env_test_reset();
	partial_payload = input;
	partial_payload.runtime_payload_page_count = 0;
	TEST_CHECK(boot_env_begin(&partial_payload) == -EINVAL);
	boot_env_test_reset();
	partial_payload = input;
	partial_payload.boot_payload_length = 0;
	TEST_CHECK(boot_env_begin(&partial_payload) == -EINVAL);
	boot_env_test_reset();
	partial_payload = input;
	partial_payload.runtime_payload = runtime_payload + 1;
	TEST_CHECK(boot_env_begin(&partial_payload) == -EINVAL);
	boot_env_test_reset();
	partial_payload = input;
	partial_payload.runtime_payload_physical++;
	TEST_CHECK(boot_env_begin(&partial_payload) == -EINVAL);
	boot_env_test_reset();
	partial_payload = input;
	partial_payload.runtime_payload_length = MEM_4K + 1;
	TEST_CHECK(boot_env_begin(&partial_payload) == -EINVAL);
	boot_env_test_reset();
	boot_env_begin_input_t payload_overlap = input;
	payload_overlap.runtime_payload_physical = input.boot_payload_physical;
	TEST_CHECK(boot_env_begin(&payload_overlap) == -EEXIST);
	TEST_CHECK(boot_env_begin(&input) == 0);
	boot_env_test_reset();
	boot_env_begin_input_t overlapping = input;
	overlapping.command_line_physical = input.kernel_image_start;
	TEST_CHECK(boot_env_begin(&overlapping) == -EEXIST);
	boot_env_test_reset();
	boot_env_begin_input_t invalid_profile = input;
	invalid_profile.requirements = (boot_env_requirements_t){0};
	TEST_CHECK(boot_env_begin(&invalid_profile) == -EINVAL);
	boot_env_test_reset();
	invalid_profile = input;
	invalid_profile.requirements.optional_handoffs =
		BOOT_ENV_HANDOFF_BOOTSTRAP_ADDRESS_SPACE;
	TEST_CHECK(boot_env_begin(&invalid_profile) == -EINVAL);
	boot_env_test_reset();
	invalid_profile = input;
	invalid_profile.provider_capabilities &=
		~BOOT_ENV_MILESTONE_RUNTIME_MAP_COMMITTED;
	TEST_CHECK(boot_env_begin(&invalid_profile) == -ENOTSUP);
	boot_env_test_reset();
	TEST_CHECK(boot_env_begin(&input) == 0);
	static const boot_mapping_range_t overlapping_mappings[] = {
		{ .physical_start = 0x200000, .page_count = 4 },
		{ .physical_start = 0x203000, .page_count = 8 },
	};
	TEST_CHECK(boot_env_publish_bootstrap_mapping(overlapping_mappings, 2)
		== -EEXIST);
	static const boot_mapping_range_t overflowing_mapping = {
		.physical_start = UINTPTR_MAX & ~MEM_4KMASK,
		.page_count = 2,
	};
	TEST_CHECK(boot_env_publish_bootstrap_mapping(&overflowing_mapping, 1)
		== -EOVERFLOW);
	static const boot_mapping_range_t mappings[] = {
		{ .physical_start = 0x200000, .page_count = 4 },
		{ .physical_start = 0x208000, .page_count = 8 },
	};
	TEST_CHECK(boot_env_publish_bootstrap_mapping(mappings, 2) == 0);
	TEST_CHECK(boot_env_publish_bootstrap_mapping(mappings, 2) == -EINVAL);
	uint64_t owned_id;
	TEST_CHECK(boot_env_resource_register(0x204000, 2,
		BOOT_RESOURCE_PAGE_TABLE, BOOT_RESOURCE_NEVER_RECLAIM,
		&owned_id) == 0);
	provider_private = 0;
	TEST_CHECK(boot_env_begin(&input) == -EINVAL);
	size_t command_line_length;
	TEST_CHECK(boot_env_command_line(&command_line_length) == command_line);
	TEST_CHECK(command_line_length == 5);
	boot_payload_view_t payload_view;
	TEST_CHECK(boot_env_boot_payload_view(&payload_view) == 0);
	TEST_CHECK(payload_view.physical_start == input.boot_payload_physical
		&& payload_view.byte_length == input.boot_payload_length
		&& payload_view.page_count == input.boot_payload_page_count);
	TEST_CHECK(boot_env_runtime_payload_view(&payload_view) == 0);
	TEST_CHECK(payload_view.physical_start == input.runtime_payload_physical
		&& payload_view.byte_length == input.runtime_payload_length
		&& payload_view.page_count == input.runtime_payload_page_count);
	TEST_CHECK(boot_env_boot_payload_view(NULL) == -EINVAL);
	TEST_CHECK(boot_env_test_resource_count() == 7);
	const boot_resource_record_t *kernel = boot_env_test_resource(0);
	const boot_resource_record_t *cmdline = boot_env_test_resource(1);
	const boot_resource_record_t *boot_payload = boot_env_test_resource(2);
	const boot_resource_record_t *runtime = boot_env_test_resource(3);
	const boot_resource_record_t *firmware = boot_env_test_resource(4);
	const boot_resource_record_t *final_map = boot_env_test_resource(5);
	TEST_CHECK(kernel && kernel->resource_id == 1
		&& kernel->kind == BOOT_RESOURCE_KERNEL_IMAGE);
	TEST_CHECK(cmdline && cmdline->resource_id == 2
		&& cmdline->kind == BOOT_RESOURCE_COMMAND_LINE);
	TEST_CHECK(boot_payload && boot_payload->resource_id == 3
		&& boot_payload->kind == BOOT_RESOURCE_BOOT_PAYLOAD);
	TEST_CHECK(runtime && runtime->resource_id == 4
		&& runtime->kind == BOOT_RESOURCE_RUNTIME_PAYLOAD);
	TEST_CHECK(firmware && firmware->resource_id == 5
		&& firmware->kind == BOOT_RESOURCE_FIRMWARE_TABLE);
	TEST_CHECK(final_map && final_map->resource_id == 6
		&& final_map->kind == BOOT_RESOURCE_FINAL_MEMORY_MAP);
	TEST_CHECK(owned_id == 7);

	boot_env_test_context_t context = {
		.expected_command_line = command_line,
		.expected_rsdp = rsdp,
	};
	TEST_CHECK(boot_env_with_page_allocator(page_allocator_consumer,
		&context) == 0);
	TEST_CHECK(context.nested_allocator_result == -EBUSY);
	uint64_t resource_id;
	TEST_CHECK(boot_env_resource_register(0x300000, 1,
		BOOT_RESOURCE_PAGE_TABLE, BOOT_RESOURCE_NEVER_RECLAIM,
		&resource_id) == 0);
	TEST_CHECK(resource_id == 8 && boot_env_test_resource_count() == 8);
	uint64_t trampoline_id;
	uint64_t parameter_id;
	TEST_CHECK(boot_env_resource_register(0x302000, 1,
		BOOT_RESOURCE_AP_TRAMPOLINE, BOOT_RESOURCE_AFTER_AP_STARTUP,
		&trampoline_id) == 0);
	TEST_CHECK(boot_env_resource_register(0x303000, 1,
		BOOT_RESOURCE_AP_PARAMETER, BOOT_RESOURCE_AFTER_AP_STARTUP,
		&parameter_id) == 0);
	TEST_CHECK(boot_env_seal_allocations() == 0);
	TEST_CHECK(boot_env_with_firmware_tables(firmware_table_consumer,
		&context) == 0);
	TEST_CHECK(context.nested_result == -EBUSY);
	TEST_CHECK(boot_env_with_firmware_tables(firmware_table_consumer,
		&context) == -EBUSY);
	boot_firmware_table_view_t stale_view;
	TEST_CHECK(boot_env_test_find_firmware_table(context.saved_scope,
		BOOT_FIRMWARE_TABLE_ACPI_RSDP, &stale_view) == -EPERM);
	prepare_calls = 0;
	TEST_CHECK(boot_env_with_memory_entries(memory_consumer, &context) == 0);
	TEST_CHECK(prepare_calls == 1);
	TEST_CHECK(context.memory_entries == 4);
	TEST_CHECK(context.mapped_entries == 2);
	TEST_CHECK(context.unmapped_entries == 2);
	TEST_CHECK(context.owned_entries == 1);
	TEST_CHECK(boot_env_with_memory_entries(memory_consumer, &context)
		== -EBUSY);
	TEST_CHECK(prepare_calls == 1 && context.memory_entries == 4);
	TEST_CHECK(boot_env_test_for_each_memory(context.saved_memory_scope,
		count_memory_entry, &context) == -EPERM);
	TEST_CHECK(boot_env_finalize() == -EINVAL);
	int completion_calls = 0;
	TEST_CHECK(boot_env_complete_all_manageable_memory(complete_success,
		&completion_calls) == -EINVAL);
	TEST_CHECK(boot_env_complete_bootstrap_address_space(complete_success,
		&completion_calls) == 0);
	TEST_CHECK(boot_env_complete_bootstrap_address_space(complete_success,
		&completion_calls) == -EINVAL);
	TEST_CHECK(boot_env_complete_canonical_physical_mapping(complete_success,
		&completion_calls) == 0);
	TEST_CHECK(completion_calls == 2);
	TEST_CHECK(boot_env_complete_canonical_physical_mapping(complete_success,
		&completion_calls) == -EINVAL);
	TEST_CHECK(boot_env_complete_all_manageable_memory(complete_success,
		&completion_calls) == 0);
	TEST_CHECK(completion_calls == 3);
	TEST_CHECK(boot_env_complete_deferred_reclaim(complete_success,
		&completion_calls) == 0);
	TEST_CHECK(completion_calls == 4);
	TEST_CHECK(boot_env_provider_milestone_complete(
		BOOT_ENV_MILESTONE_FINAL_MAP_CAPTURED
			| BOOT_ENV_MILESTONE_FIRMWARE_EXITED
			| BOOT_ENV_MILESTONE_RUNTIME_MAP_COMMITTED) == 0);
	TEST_CHECK(boot_env_allocations_sealed());
	TEST_CHECK(boot_env_with_page_allocator(page_allocator_consumer,
		&context) == -EPERM);
	TEST_CHECK(boot_env_resource_register(0x301000, 1,
		BOOT_RESOURCE_PAGE_TABLE, BOOT_RESOURCE_NEVER_RECLAIM,
		NULL) == -EPERM);
	TEST_CHECK(boot_env_test_resource_count() == 10);
	TEST_CHECK(boot_resource_release(parameter_id,
		BOOT_RESOURCE_RELEASE_AP_STARTUP) == -EPERM);
	TEST_CHECK(boot_env_finalize() == 0);
	TEST_CHECK(boot_resource_release(parameter_id,
		BOOT_RESOURCE_RELEASE_BOOT_ENV_FINALIZED) == -EINVAL);
	TEST_CHECK(boot_resource_release(parameter_id,
		BOOT_RESOURCE_RELEASE_AP_STARTUP) == 0);
	TEST_CHECK(boot_resource_release(parameter_id,
		BOOT_RESOURCE_RELEASE_AP_STARTUP) == -EINVAL);
	TEST_CHECK(boot_resource_promote_never_reclaim(trampoline_id,
		BOOT_RESOURCE_RELEASE_AP_STARTUP) == 0);
	const boot_resource_record_t *trampoline =
		boot_env_resource_find(trampoline_id);
	TEST_CHECK(trampoline
		&& trampoline->reclaim_policy == BOOT_RESOURCE_NEVER_RECLAIM);
	TEST_CHECK(boot_env_command_line(NULL) == NULL);
	TEST_CHECK(boot_env_boot_payload_view(&payload_view) == -EPERM);
	TEST_CHECK(boot_env_runtime_payload_view(&payload_view) == -EPERM);

	boot_env_test_reset();
	TEST_CHECK(boot_env_begin(&input) == 0);
	TEST_CHECK(boot_env_complete_bootstrap_address_space(
		complete_success, NULL) == -EINVAL);
	for(size_t i = boot_env_test_resource_count(); i < 4096; ++i) {
		uintptr_t base = 0x100000000ULL + i * MEM_4K;
		TEST_CHECK(boot_env_resource_register(base, 1,
			BOOT_RESOURCE_PAGE_TABLE, BOOT_RESOURCE_NEVER_RECLAIM,
			NULL) == 0);
	}
	TEST_CHECK(boot_env_resource_register(0x200000000ULL, 1,
		BOOT_RESOURCE_PAGE_TABLE, BOOT_RESOURCE_NEVER_RECLAIM,
		NULL) == -ENOSPC);
	return true;
}
