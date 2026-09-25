#include <service/experimental/registry_actor.h>
#include <zero/experimental/endpoint_syscall.h>
#include <service/experimental/registry_wire_codec.h>

typedef struct actor_message_buffer {
	zero_experimental_endpoint_receive_descriptor_t descriptor;
	uint8_t bytes[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX];
} actor_message_buffer_t;

typedef struct actor_reply_buffer {
	zero_experimental_endpoint_send_descriptor_t descriptor;
	uint8_t bytes[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX];
} actor_reply_buffer_t;

typedef struct actor_external_prepare {
	registry_dispatch_completion_t completion;
	uint64_t listener_branch;
	uint64_t lease_branch;
	uint64_t client_branch;
} actor_external_prepare_t;

enum {
	ACTOR_CLEANUP_SOURCE = 1,
	ACTOR_CLEANUP_BRANCH_COMMIT,
	ACTOR_CLEANUP_BRANCH_ROLLBACK,
};

enum {
	ACTOR_CLEANUP_REVOKE = 1,
	ACTOR_CLEANUP_CLOSE,
};

static uint16_t read_u16(const uint8_t *bytes) {
	return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

static uint32_t read_u32(const uint8_t *bytes) {
	return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8
		| (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static uint64_t read_u64(const uint8_t *bytes) {
	return (uint64_t)read_u32(bytes) | (uint64_t)read_u32(bytes + 4) << 32;
}

static void write_u16(uint8_t *bytes, uint16_t value) {
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
}

static void write_u32(uint8_t *bytes, uint32_t value) {
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
	bytes[2] = (uint8_t)(value >> 16);
	bytes[3] = (uint8_t)(value >> 24);
}

static void write_u64(uint8_t *bytes, uint64_t value) {
	write_u32(bytes, (uint32_t)value);
	write_u32(bytes + 4, (uint32_t)(value >> 32));
}

static zero_experimental_registry_wire_v1_status_t wire_status(
		registry_status_t status) {
	switch(status) {
	case REGISTRY_OK: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
	case REGISTRY_INVALID_ARGUMENT: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	case REGISTRY_NOT_AUTHORIZED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_AUTHORIZED;
	case REGISTRY_NOT_FOUND: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_FOUND;
	case REGISTRY_ALREADY_EXISTS: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_ALREADY_EXISTS;
	case REGISTRY_NOT_SUPPORTED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_SUPPORTED;
	case REGISTRY_RESOURCE_EXHAUSTED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	case REGISTRY_STALE_GENERATION: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_STALE_GENERATION;
	case REGISTRY_PROVIDER_DEAD: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROVIDER_DEAD;
	case REGISTRY_OVERFLOW_REQUIRED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OVERFLOW_REQUIRED;
	case REGISTRY_INTERNAL_ERROR: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	default: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	}
}

static void actor_owner_assert(void *opaque) {
	zero_experimental_registry_actor_t *actor = opaque;
	if(!actor || !actor->dispatching) {
		if(actor) actor->failed = true;
	}
}

static zero_experimental_registry_actor_enrollment_t *actor_enrollment(
		zero_experimental_registry_actor_t *actor, uint64_t identity) {
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS; i++)
		if(actor->enrollments[i].occupied
				&& actor->enrollments[i].identity == identity)
			return &actor->enrollments[i];
	return NULL;
}

static void reply_header(uint8_t *bytes, uint16_t opcode, uint32_t size,
		uint64_t request_id,
		zero_experimental_registry_wire_v1_status_t status) {
	memset(bytes, 0, size);
	write_u32(bytes, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC);
	write_u16(bytes + 4, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION);
	write_u16(bytes + 6, opcode);
	write_u32(bytes + 8, size);
	write_u64(bytes + 16, request_id);
	write_u32(bytes + 32, status);
}

static int actor_send(zero_experimental_registry_actor_enrollment_t *enrollment,
		const uint8_t *bytes, uint32_t size) {
	actor_reply_buffer_t reply = {0};
	reply.descriptor.size = sizeof(reply.descriptor) + size;
	reply.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	reply.descriptor.inline_length = size;
	reply.descriptor.inline_offset = sizeof(reply.descriptor);
	memcpy(reply.bytes, bytes, size);
	return (int)zero_experimental_endpoint_send(enrollment->reply_send_endpoint,
		&reply.descriptor);
}

static size_t actor_cleanup_debt_available(
		const zero_experimental_registry_actor_t *actor) {
	size_t available = 0;
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_CLEANUP_DEBTS; i++)
		if(!actor->cleanup_debts[i].handle) available++;
	return available;
}

static bool actor_cleanup_reserve(zero_experimental_registry_actor_t *actor,
		size_t count) {
	return actor_cleanup_debt_available(actor) >= count;
}

static bool actor_source_terminal(int64_t result) {
	return result == 0 || result == -SYSCALL_EALREADY
		|| result == -SYSCALL_EBADF || (result == -SYSCALL_EOBJCLOSED || result == -SYSCALL_EPEERDEAD)
		|| result == -SYSCALL_EKEYREVOKED;
}

static void actor_cleanup_debt_add(zero_experimental_registry_actor_t *actor,
		uint64_t handle, uint64_t source_handle, uint8_t operation,
		uint8_t stage) {
	if(!handle) return;
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_CLEANUP_DEBTS; i++) {
		if(actor->cleanup_debts[i].handle) continue;
		actor->cleanup_debts[i] = (zero_experimental_registry_actor_cleanup_debt_t) {
			.handle = handle,
			.source_handle = source_handle,
			.operation = operation,
			.stage = stage,
		};
		return;
	}
	actor->failed = true;
}

static void actor_source_cleanup(zero_experimental_registry_actor_t *actor,
		uint64_t handle) {
	if(!handle) return;
	int64_t result = zero_cap_revoke(handle);
	if(!actor_source_terminal(result)) {
		actor_cleanup_debt_add(actor, handle, 0, ACTOR_CLEANUP_SOURCE,
			ACTOR_CLEANUP_REVOKE);
		return;
	}
	result = zero_cap_close(handle);
	if(!actor_source_terminal(result))
		actor_cleanup_debt_add(actor, handle, 0, ACTOR_CLEANUP_SOURCE,
			ACTOR_CLEANUP_CLOSE);
}

static void actor_publication_cleanup(zero_experimental_registry_actor_t *actor,
		const registry_publication_cleanup_t *cleanup) {
	actor_source_cleanup(actor, cleanup->listener_source_handle);
	actor_source_cleanup(actor, cleanup->lease_source_handle);
}

static void actor_cleanup_debts_retry(zero_experimental_registry_actor_t *actor) {
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_CLEANUP_DEBTS; i++) {
		zero_experimental_registry_actor_cleanup_debt_t *debt = &actor->cleanup_debts[i];
		if(!debt->handle) continue;
		int result = -SYSCALL_EINVAL;
		if(debt->operation == ACTOR_CLEANUP_SOURCE) {
			if(debt->stage == ACTOR_CLEANUP_REVOKE) {
				result = (int)zero_cap_revoke(debt->handle);
				if(actor_source_terminal(result))
					debt->stage = ACTOR_CLEANUP_CLOSE;
			}
			if(debt->stage == ACTOR_CLEANUP_CLOSE)
				result = (int)zero_cap_close(debt->handle);
		} else if(debt->operation == ACTOR_CLEANUP_BRANCH_ROLLBACK)
			result = actor->backend.worker.capability_branch_rollback(
				&actor->backend, debt->handle);
		else result = actor->backend.worker.capability_branch_commit(
			&actor->backend, debt->handle);
		if(result == 0 || (debt->operation == ACTOR_CLEANUP_SOURCE
				&& actor_source_terminal(result))) {
			uint64_t source_handle = debt->source_handle;
			memset(debt, 0, sizeof(*debt));
			actor_source_cleanup(actor, source_handle);
		}
	}
}

static void actor_branch_rollback(zero_experimental_registry_actor_t *actor,
		uint64_t *branch, uint64_t *source_handle) {
	if(!*branch) return;
	if(actor->backend.worker.capability_branch_rollback(&actor->backend,
			*branch) != 0) {
		actor_cleanup_debt_add(actor, *branch,
			source_handle ? *source_handle : 0,
			ACTOR_CLEANUP_BRANCH_ROLLBACK, 0);
		if(source_handle) *source_handle = 0;
	}
	*branch = 0;
}

static void actor_external_abort(zero_experimental_registry_actor_t *actor,
		actor_external_prepare_t *external) {
	actor_branch_rollback(actor, &external->listener_branch,
		&external->completion.publication_listener_source_handle);
	actor_branch_rollback(actor, &external->lease_branch,
		&external->completion.publication_lease_source_handle);
	actor_branch_rollback(actor, &external->client_branch, NULL);
	actor_source_cleanup(actor,
		external->completion.publication_listener_source_handle);
	actor_source_cleanup(actor,
		external->completion.publication_lease_source_handle);
	memset(external, 0, sizeof(*external));
}

static zero_experimental_registry_wire_v1_status_t actor_prepare_publish(
		zero_experimental_registry_actor_t *actor,
		zero_experimental_registry_actor_enrollment_t *enrollment,
		const void *snapshot, size_t snapshot_size,
		actor_external_prepare_t *external) {
	registry_key_t key;
	registry_property_t properties[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX];
	uint8_t property_count;
	uint16_t major, minor;
	uint64_t nonce, expected_generation;
	uint32_t queue_depth, maximum_inline, maximum_queued_inline;
	zero_experimental_registry_wire_v1_status_t status =
		zero_experimental_registry_wire_v1_parse_publish_descriptor(snapshot,
		snapshot_size, &key, &major, &minor, properties, &property_count,
		&nonce, &expected_generation, &queue_depth, &maximum_inline,
		&maximum_queued_inline);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	zero_experimental_registry_endpoint_limits_t limits = {
		.queue_depth = queue_depth,
		.maximum_inline_bytes = maximum_inline,
		.maximum_queued_inline_bytes = maximum_queued_inline,
	};
	zero_experimental_registry_publication_endpoint_plan_t plan;
	if(zero_experimental_registry_publication_endpoint_plan(&limits, &plan) != 0)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	zero_experimental_endpoint_create_descriptor_t listener = {
		.size = sizeof(listener),
		.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
		.queue_depth = plan.listener.limits.queue_depth,
		.maximum_inline_bytes = plan.listener.limits.maximum_inline_bytes,
		.maximum_attachments = plan.listener.limits.maximum_attachments,
		.maximum_queued_inline_bytes
			= plan.listener.limits.maximum_queued_inline_bytes,
		.maximum_queued_slice_bytes
			= plan.listener.limits.maximum_queued_slice_bytes,
		.maximum_slice_bytes_per_message
			= plan.listener.limits.maximum_slice_bytes_per_message,
		.rights = plan.listener.source_rights,
		.capability_flags = plan.listener.source_flags,
		.resource_domain = actor->resource_domain,
		.lifetime_owner_process = enrollment->process_install_capability,
	};
	zero_experimental_endpoint_create_descriptor_t lease = {
		.size = sizeof(lease),
		.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH,
		.queue_depth = plan.lease.limits.queue_depth,
		.maximum_inline_bytes = plan.lease.limits.maximum_inline_bytes,
		.maximum_attachments = plan.lease.limits.maximum_attachments,
		.maximum_queued_inline_bytes
			= plan.lease.limits.maximum_queued_inline_bytes,
		.maximum_queued_slice_bytes = plan.lease.limits.maximum_queued_slice_bytes,
		.maximum_slice_bytes_per_message
			= plan.lease.limits.maximum_slice_bytes_per_message,
		.rights = plan.lease.source_rights,
		.capability_flags = plan.lease.source_flags,
		.resource_domain = actor->resource_domain,
		.lifetime_owner_process = enrollment->process_install_capability,
	};
	int64_t result = zero_experimental_endpoint_create(&listener);
	if(result < 0) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	external->completion.publication_listener_source_handle = (uint64_t)result;
	result = zero_experimental_endpoint_create(&lease);
	if(result < 0) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	external->completion.publication_lease_source_handle = (uint64_t)result;
	if(actor->backend.worker.capability_branch_prepare(&actor->backend,
			external->completion.publication_listener_source_handle,
			enrollment->process_install_capability,
			plan.provider_listener_rights, plan.provider_listener_flags,
			&external->listener_branch,
			&external->completion.provider_listener_reply_handle) != 0)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	if(actor->backend.worker.capability_branch_prepare(&actor->backend,
			external->completion.publication_lease_source_handle,
			enrollment->process_install_capability,
			plan.provider_lease_rights, plan.provider_lease_flags,
			&external->lease_branch,
			&external->completion.provider_lease_reply_handle) != 0)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

static zero_experimental_registry_wire_v1_status_t actor_prepare_connect(
		zero_experimental_registry_actor_t *actor,
		zero_experimental_registry_actor_enrollment_t *enrollment,
		const void *snapshot, size_t snapshot_size,
		actor_external_prepare_t *external) {
	registry_key_t key;
	registry_property_t properties[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX];
	uint8_t property_count;
	uint16_t major, minimum_minor;
	uint64_t minimum_generation;
	zero_experimental_registry_wire_v1_status_t status =
		zero_experimental_registry_wire_v1_parse_connect_descriptor(snapshot,
		snapshot_size, &key, &major, &minimum_minor, properties,
		&property_count, &minimum_generation);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	registry_connect_tx_t probe = {0};
	uint64_t previous_next_incarnation = actor->core.next_incarnation;
	status = wire_status(registry_connect_prepare_properties(&actor->core,
		enrollment->identity, &key, major, minimum_minor, properties,
		property_count, minimum_generation, &probe));
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	probe.actual_rights = read_u64((const uint8_t *)snapshot + 136);
	probe.actual_flags = read_u32((const uint8_t *)snapshot + 144);
	if(actor->backend.worker.capability_branch_prepare(&actor->backend,
			probe.listener, enrollment->process_install_capability,
			probe.actual_rights, probe.actual_flags, &external->client_branch,
			&external->completion.client_endpoint_reply_handle) != 0)
		status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	registry_connect_abort(&actor->core, &probe);
	if(actor->core.next_incarnation == previous_next_incarnation + 1)
		actor->core.next_incarnation = previous_next_incarnation;
	external->completion.installed_client_branch = external->client_branch;
	return status;
}

static int actor_snapshot_descriptor(zero_experimental_registry_actor_t *actor,
		zero_experimental_registry_actor_enrollment_t *enrollment, size_t *out_size) {
	int64_t result = zero_memory_map(enrollment->descriptor_slice,
		enrollment->descriptor_scratch_address, MEMORY_PROT_READ);
	if(result != 0) return (int)result;
	const uint8_t *mapped = (const void *)enrollment->descriptor_scratch_address;
	size_t size = enrollment->descriptor_size >= 4 ? read_u32(mapped) : 0;
	if(size < sizeof(zero_experimental_registry_wire_v1_descriptor_header_t)
			|| size > enrollment->descriptor_size
			|| size > sizeof(actor->descriptor_snapshot)) result = -SYSCALL_EINVAL;
	else memcpy(actor->descriptor_snapshot, mapped, size);
	int64_t unmap = zero_memory_unmap(enrollment->descriptor_slice);
	if(result == 0 && unmap != 0) result = unmap;
	if(result == 0) *out_size = size;
	return (int)result;
}

static zero_experimental_registry_wire_v1_status_t actor_dispatch(
		zero_experimental_registry_actor_t *actor,
		zero_experimental_registry_actor_enrollment_t *enrollment, const uint8_t *message,
		size_t message_size, size_t descriptor_size) {
	actor_external_prepare_t external = {0};
	uint16_t opcode = read_u16(message + 6);
	zero_experimental_registry_wire_v1_status_t status;
	if(!actor_cleanup_reserve(actor, 5))
		status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	else if(opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH)
		status = actor_prepare_publish(actor, enrollment,
			actor->descriptor_snapshot, descriptor_size, &external);
	else if(opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT)
		status = actor_prepare_connect(actor, enrollment,
			actor->descriptor_snapshot, descriptor_size, &external);
	else status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_SUPPORTED;
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
		actor_external_abort(actor, &external);
		uint8_t reply[40];
		reply_header(reply, opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH
			? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH_REPLY : opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT
			? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT_REPLY : opcode, sizeof(reply),
			read_u64(message + 16), status);
		return actor_send(enrollment, reply, sizeof(reply)) == 0
			? status : ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	}

	registry_dispatch_tx_t *transaction = &actor->dispatch_transaction;
	registry_dispatch_output_t *output = &actor->dispatch_output;
	memset(transaction, 0, sizeof(*transaction));
	memset(output, 0, sizeof(*output));
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&actor->core, enrollment->identity,
		message, message_size, actor->descriptor_snapshot, descriptor_size,
		&external.completion, transaction, output);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
		zero_experimental_registry_wire_v1_dispatch_abort(&actor->core, transaction);
		actor_external_abort(actor, &external);
		return actor_send(enrollment, output->inline_bytes, output->inline_size) == 0
			? status : ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	}
	status = zero_experimental_registry_wire_v1_dispatch_commit(&actor->core, transaction);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
		actor_external_abort(actor, &external);
		reply_header(output->inline_bytes, opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH
			? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH_REPLY : ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT_REPLY, 40,
			read_u64(message + 16), status);
		output->inline_size = 40;
		return actor_send(enrollment, output->inline_bytes, output->inline_size) == 0
			? status : ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	}
	if(actor_send(enrollment, output->inline_bytes, output->inline_size) != 0) {
		/* Publish send failure is compensated by a generation-recorded removal. */
		actor_external_abort(actor, &external);
		if(opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH) {
			registry_key_t key;
			registry_property_t properties[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX];
			uint8_t count;
			uint16_t major, minor;
			uint64_t nonce, expected, generation;
			uint32_t queue_depth, maximum_inline, maximum_queued_inline;
			registry_status_t compensation = REGISTRY_INTERNAL_ERROR;
			if(actor_cleanup_reserve(actor, 2)
					&& zero_experimental_registry_wire_v1_parse_publish_descriptor(actor->descriptor_snapshot,
					descriptor_size, &key, &major, &minor, properties, &count,
					&nonce, &expected, &queue_depth, &maximum_inline,
					&maximum_queued_inline)
					== ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
				generation = read_u64(output->inline_bytes + 40);
				compensation = registry_unpublish_collect(&actor->core,
						enrollment->identity, &key, generation, 2,
						NULL);
			}
			if(compensation != REGISTRY_OK) actor->failed = true;
		}
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	}
	uint64_t branches[] = {
		external.listener_branch,
		external.lease_branch,
		external.client_branch,
	};
	for(size_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++) {
		if(!branches[i]) continue;
		if(actor->backend.worker.capability_branch_commit(&actor->backend,
				branches[i]) != 0)
			actor_cleanup_debt_add(actor, branches[i], 0,
				ACTOR_CLEANUP_BRANCH_COMMIT, 0);
	}
	if(actor->failed) {
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	}
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

void zero_experimental_registry_actor_init(zero_experimental_registry_actor_t *actor,
		uint64_t epoch, uint64_t resource_domain) {
	if(!actor) return;
	memset(actor, 0, sizeof(*actor));
	actor->resource_domain = resource_domain;
	registry_init(&actor->core, epoch);
	registry_set_owner_assert(&actor->core, actor_owner_assert, actor);
	zero_experimental_registry_backend_init(&actor->backend, NULL, NULL, 0, 0);
}

registry_status_t zero_experimental_registry_actor_enroll(
		zero_experimental_registry_actor_t *actor,
		const zero_experimental_registry_actor_enrollment_t *enrollment) {
	if(!actor || !enrollment || !zero_contract_identity_valid(
			&enrollment->contract_identity) || !enrollment->identity
			|| !enrollment->process_install_capability
			|| !enrollment->request_receive_endpoint
			|| !enrollment->reply_send_endpoint || !enrollment->descriptor_slice
			|| !enrollment->descriptor_token
			|| (enrollment->descriptor_scratch_address & (ZERO_PAGE_SIZE - 1))
			|| enrollment->descriptor_size == 0
			|| enrollment->descriptor_size > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_MAX)
		return REGISTRY_INVALID_ARGUMENT;
	if(actor_enrollment(actor, enrollment->identity))
		return REGISTRY_ALREADY_EXISTS;
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS; i++)
		if(actor->enrollments[i].occupied
				&& actor->enrollments[i].descriptor_scratch_address
					== enrollment->descriptor_scratch_address)
			return REGISTRY_INVALID_ARGUMENT;
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS; i++) {
		if(actor->enrollments[i].occupied) continue;
		actor->dispatching = true;
		registry_status_t status = registry_enroll_with_contract(&actor->core,
			&enrollment->contract_identity,
			enrollment->identity, enrollment->process_install_capability,
			enrollment->request_receive_endpoint, 0, enrollment->provider);
		actor->dispatching = false;
		if(status != REGISTRY_OK) return status;
		actor->enrollments[i] = *enrollment;
		actor->enrollments[i].occupied = true;
		return REGISTRY_OK;
	}
	return REGISTRY_RESOURCE_EXHAUSTED;
}

registry_status_t zero_experimental_registry_actor_provider_dead(
		zero_experimental_registry_actor_t *actor, uint64_t identity, uint16_t reason) {
	if(!actor || !identity) return REGISTRY_INVALID_ARGUMENT;
	zero_experimental_registry_actor_enrollment_t *enrollment = actor_enrollment(actor,
		identity);
	if(!enrollment || !enrollment->provider) return REGISTRY_NOT_FOUND;
	size_t cleanup_count = 0;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		if(actor->core.publications[i].provider_identity == identity
				&& actor->core.publications[i].state
					!= REGISTRY_PUBLICATION_FREE)
			cleanup_count += 2;
	if(!actor_cleanup_reserve(actor, cleanup_count))
		return REGISTRY_RESOURCE_EXHAUSTED;
	registry_publication_cleanup_t cleanup[REGISTRY_MAX_PUBLICATIONS];
	uint8_t count = 0;
	actor->dispatching = true;
	registry_status_t status = registry_provider_dead_collect(&actor->core,
		identity, reason, cleanup, &count);
	actor->dispatching = false;
	if(status != REGISTRY_OK) return status;
	for(uint8_t i = 0; i < count; i++)
		actor_publication_cleanup(actor, &cleanup[i]);
	return REGISTRY_OK;
}

registry_status_t zero_experimental_registry_actor_unenroll(
		zero_experimental_registry_actor_t *actor, uint64_t identity) {
	if(!actor || !identity) return REGISTRY_INVALID_ARGUMENT;
	zero_experimental_registry_actor_enrollment_t *enrollment = actor_enrollment(actor,
		identity);
	if(!enrollment) return REGISTRY_NOT_FOUND;
	size_t cleanup_count = 3 + (enrollment->descriptor_memory != 0);
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		if(actor->core.publications[i].provider_identity == identity
				&& actor->core.publications[i].state
					!= REGISTRY_PUBLICATION_FREE)
			cleanup_count += 2;
	for(size_t i = 0; i < REGISTRY_MAX_WATCHES; i++)
		if(actor->core.watches[i].occupied
				&& actor->core.watches[i].client_identity == identity)
			cleanup_count++;
	if(!actor_cleanup_reserve(actor, cleanup_count))
		return REGISTRY_RESOURCE_EXHAUSTED;
	registry_unenroll_result_t result;
	actor->dispatching = true;
	registry_status_t status = registry_unenroll(&actor->core, identity,
		2, &result);
	actor->dispatching = false;
	if(status != REGISTRY_OK) return status;
	for(uint8_t i = 0; i < result.publication_count; i++)
		actor_publication_cleanup(actor, &result.publications[i]);
	for(uint8_t i = 0; i < result.watch_count; i++)
		actor_source_cleanup(actor, result.watch_send_handles[i]);
	actor_source_cleanup(actor, enrollment->request_receive_endpoint);
	actor_source_cleanup(actor, enrollment->reply_send_endpoint);
	actor_source_cleanup(actor, enrollment->descriptor_slice);
	actor_source_cleanup(actor, enrollment->descriptor_memory);
	memset(enrollment, 0, sizeof(*enrollment));
	return REGISTRY_OK;
}

int zero_experimental_registry_actor_maintenance(zero_experimental_registry_actor_t *actor) {
	if(!actor || actor->failed) return -SYSCALL_EIO;
	actor_cleanup_debts_retry(actor);
	return actor->failed ? -SYSCALL_EIO : 0;
}

int zero_experimental_registry_actor_process_one(zero_experimental_registry_actor_t *actor,
		uint64_t identity) {
	if(!actor || actor->failed) return -SYSCALL_EIO;
	if(zero_experimental_registry_actor_maintenance(actor) != 0) return -SYSCALL_EIO;
	zero_experimental_registry_actor_enrollment_t *enrollment = actor_enrollment(actor,
		identity);
	if(!enrollment) return -SYSCALL_ENOENT;
	actor_message_buffer_t request = {0};
	request.descriptor.size = sizeof(request);
	request.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	request.descriptor.flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT;
	request.descriptor.deadline_ns = UINT64_MAX;
	request.descriptor.inline_capacity = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX;
	request.descriptor.inline_offset = sizeof(request.descriptor);
	int64_t result = zero_experimental_endpoint_receive(
		enrollment->request_receive_endpoint,
		&request.descriptor);
	if(result != 0) return (int)result;
	uint32_t size = request.descriptor.inline_length;
	uint16_t opcode = size >= sizeof(zero_experimental_registry_wire_v1_message_header_t)
		? read_u16(request.bytes + 6) : 0;
	uint64_t request_id = size >= sizeof(zero_experimental_registry_wire_v1_message_header_t)
		? read_u64(request.bytes + 16) : 0;
	bool valid = size == sizeof(zero_experimental_registry_wire_v1_message_header_t)
		&& read_u32(request.bytes) == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC
		&& read_u16(request.bytes + 4) == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION
		&& read_u32(request.bytes + 8) == size
		&& read_u32(request.bytes + 12) == 0
		&& read_u64(request.bytes + 24) == enrollment->descriptor_token;
	if(!valid) {
		uint8_t reply[40];
		reply_header(reply, opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH
			? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH_REPLY : opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT
			? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT_REPLY : opcode, sizeof(reply), request_id,
			ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT);
		return actor_send(enrollment, reply, sizeof(reply));
	}
	size_t descriptor_size = 0;
	result = actor_snapshot_descriptor(actor, enrollment, &descriptor_size);
	if(result != 0) return (int)result;
	actor->dispatching = true;
	zero_experimental_registry_wire_v1_status_t status = actor_dispatch(actor,
		enrollment, request.bytes,
		size, descriptor_size);
	actor->dispatching = false;
	if(actor->failed || status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR)
		return -SYSCALL_EIO;
	return 0;
}

__attribute__((noreturn)) void zero_experimental_registry_actor_loop(
		zero_experimental_registry_actor_t *actor, uint64_t identity) {
	for(;;) if(zero_experimental_registry_actor_process_one(actor, identity) != 0)
		process_exit(90);
}
