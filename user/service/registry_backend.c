#include <service/experimental/registry_runtime.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/memory_slice.h>

static int64_t backend_default_syscall(void *opaque, uint64_t number,
		uint64_t argument0, uint64_t argument1, uint64_t argument2,
		uint64_t argument3, uint64_t argument4, uint64_t argument5) {
	(void)opaque;
	return zero_syscall6(number, argument0, argument1, argument2, argument3,
		argument4, argument5);
}

static int64_t backend_syscall(zero_experimental_registry_backend_t *backend,
		uint64_t number, uint64_t argument0, uint64_t argument1,
		uint64_t argument2, uint64_t argument3, uint64_t argument4,
		uint64_t argument5) {
	return backend->syscall(backend->syscall_opaque, number, argument0,
		argument1, argument2, argument3, argument4, argument5);
}

static int backend_result_cleanup(zero_experimental_registry_backend_t *backend,
		bool close_source) {
	if(backend->result_memory && backend->result_memory_mapped) {
		int64_t result = backend_syscall(backend, SYSCALL_MEMORY_UNMAP,
			backend->result_memory, 0, 0, 0, 0, 0);
		if(result != 0) return (int)result;
		backend->result_memory_mapped = false;
	}
	if(backend->result_memory) {
		int64_t result = backend_syscall(backend, SYSCALL_CAP_CLOSE,
			backend->result_memory, 0, 0, 0, 0, 0);
		if(result != 0) return (int)result;
		backend->result_memory = 0;
		backend->result_allocation_size = 0;
		backend->result_memory_sealed = false;
	}
	if(close_source && backend->result_source) {
		int64_t result = backend_syscall(backend, SYSCALL_CAP_CLOSE,
			backend->result_source, 0, 0, 0, 0, 0);
		if(result != 0) return (int)result;
		backend->result_source = 0;
	}
	return 0;
}

static int backend_endpoint_send(void *opaque, uint64_t endpoint_handle,
		const void *inline_bytes, uint32_t inline_size) {
	zero_experimental_registry_backend_t *backend = opaque;
	if(!backend || !endpoint_handle || (!inline_bytes && inline_size)
			|| inline_size > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX)
		return REGISTRY_WORKER_FAILED;
	struct {
		zero_experimental_endpoint_send_descriptor_t descriptor;
		uint8_t bytes[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX];
	} request = {0};
	request.descriptor.size = sizeof(request.descriptor) + inline_size;
	request.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	request.descriptor.inline_length = inline_size;
	request.descriptor.inline_offset = inline_size
		? sizeof(request.descriptor) : 0;
	if(inline_size) memcpy(request.bytes, inline_bytes, inline_size);
	int64_t result = backend_syscall(backend,
		ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND,
		endpoint_handle, (uintptr_t)&request.descriptor, 0, 0, 0, 0);
	if(result == 0) return REGISTRY_WORKER_OK;
	if(result == -SYSCALL_EAGAIN) return REGISTRY_WORKER_AGAIN;
	if((result == -SYSCALL_EOBJCLOSED || result == -SYSCALL_EPEERDEAD)
			|| result == -SYSCALL_EKEYREVOKED
			|| result == -SYSCALL_EBADF)
		return REGISTRY_WORKER_CLOSED;
	return REGISTRY_WORKER_FAILED;
}

static int backend_branch_rollback(void *opaque, uint64_t branch);

static int backend_branch_prepare(void *opaque, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t rights, uint32_t flags,
		uint64_t *out_branch, uint64_t *out_target_handle) {
	zero_experimental_registry_backend_t *backend = opaque;
	if(out_branch) *out_branch = 0;
	if(out_target_handle) *out_target_handle = 0;
	if(!backend || !source_handle || !target_install_capability || !rights
			|| !out_branch || !out_target_handle
			|| (flags & ~CAP_ENTRY_FLAGS_MASK))
		return -SYSCALL_EINVAL;
	uint64_t staging_rights = rights | ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_RIGHTS;
	uint32_t staging_flags = flags | ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_FLAGS;
	int64_t staging = backend_syscall(backend, SYSCALL_CAP_DUPLICATE,
		source_handle, staging_rights, staging_flags, 0, 0, 0);
	if(staging < 0) return (int)staging;
	int64_t target = backend_syscall(backend, SYSCALL_CAP_DERIVE,
		(uint64_t)staging, target_install_capability, rights, flags, 0, 0);
	if(target < 0) {
		if(backend_branch_rollback(backend, (uint64_t)staging) != 0)
			*out_branch = (uint64_t)staging;
		return (int)target;
	}
	*out_branch = (uint64_t)staging;
	*out_target_handle = (uint64_t)target;
	return 0;
}

static int backend_branch_commit(void *opaque, uint64_t branch) {
	zero_experimental_registry_backend_t *backend = opaque;
	if(!backend || !branch) return -SYSCALL_EINVAL;
	return (int)backend_syscall(backend, SYSCALL_CAP_CLOSE, branch,
		0, 0, 0, 0, 0);
}

static int backend_branch_rollback(void *opaque, uint64_t branch) {
	zero_experimental_registry_backend_t *backend = opaque;
	if(!backend || !branch) return -SYSCALL_EINVAL;
	size_t pending_slot = ZERO_EXPERIMENTAL_REGISTRY_MAX_PENDING_ROLLBACK_CLOSE;
	bool close_pending = false;
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_MAX_PENDING_ROLLBACK_CLOSE; i++) {
		if(backend->rollback_close_pending[i] == branch) {
			pending_slot = i;
			close_pending = true;
			break;
		}
		if(pending_slot == ZERO_EXPERIMENTAL_REGISTRY_MAX_PENDING_ROLLBACK_CLOSE
				&& backend->rollback_close_pending[i] == 0)
			pending_slot = i;
	}
	if(!close_pending) {
		if(pending_slot == ZERO_EXPERIMENTAL_REGISTRY_MAX_PENDING_ROLLBACK_CLOSE)
			return -SYSCALL_ENOSPC;
		int64_t result = backend_syscall(backend, SYSCALL_CAP_REVOKE, branch,
			0, 0, 0, 0, 0);
		if(result != 0) return (int)result;
		backend->rollback_close_pending[pending_slot] = branch;
	}
	int64_t result = backend_syscall(backend, SYSCALL_CAP_CLOSE, branch,
		0, 0, 0, 0, 0);
	if(result == 0) backend->rollback_close_pending[pending_slot] = 0;
	return (int)result;
}

static int backend_capability_close(void *opaque,
		uint64_t target_install_capability, uint64_t handle) {
	zero_experimental_registry_backend_t *backend = opaque;
	if(!backend || !handle) return -SYSCALL_EINVAL;
	/* There is no remote-close syscall; this backend only closes local handles. */
	if(target_install_capability != 0) return -SYSCALL_ENOTSUP;
	if(handle == backend->result_source)
		return backend_result_cleanup(backend, true);
	return (int)backend_syscall(backend, SYSCALL_CAP_CLOSE, handle,
		0, 0, 0, 0, 0);
}

static int backend_result_slice_create(void *opaque, const void *bytes,
		size_t size, uint64_t *out_source_handle) {
	zero_experimental_registry_backend_t *backend = opaque;
	if(out_source_handle) *out_source_handle = 0;
	if(!backend || !bytes || size == 0 || !out_source_handle
			|| (backend->result_scratch_address & (ZERO_PAGE_SIZE - 1)))
		return -SYSCALL_EINVAL;
	if(backend->result_source) return -SYSCALL_EBUSY;
	if(backend->result_memory) {
		int cleanup = backend_result_cleanup(backend, false);
		if(cleanup != 0) return cleanup;
	}
	if(size > UINT64_MAX - (ZERO_PAGE_SIZE - 1)) return -SYSCALL_EOVERFLOW;
	uint64_t allocation_size = (size + ZERO_PAGE_SIZE - 1)
		& ~(ZERO_PAGE_SIZE - 1);
	if(allocation_size > backend->result_scratch_capacity)
		return -SYSCALL_ENOSPC;
	uint64_t memory_rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT
		| CAP_RIGHT_MEMORY_SEAL
		| ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE;
	int64_t memory = backend_syscall(backend, SYSCALL_MEMORY_CREATE,
		allocation_size, memory_rights, ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_FLAGS,
		0, 0, 0);
	if(memory < 0) return (int)memory;
	backend->result_memory = (uint64_t)memory;
	backend->result_allocation_size = allocation_size;
	int64_t result = backend_syscall(backend, SYSCALL_MEMORY_MAP,
		(uint64_t)memory, backend->result_scratch_address,
		MEMORY_PROT_READ | MEMORY_PROT_WRITE, 0, 0, 0);
	if(result != 0) goto fail;
	backend->result_memory_mapped = true;
	memcpy((void *)backend->result_scratch_address, bytes, size);
	result = backend_syscall(backend, SYSCALL_MEMORY_PROTECT,
		(uint64_t)memory, MEMORY_PROT_READ, 0, 0, 0, 0);
	if(result != 0) goto fail;
	zero_experimental_memory_slice_create_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH,
		.parent_memory = (uint64_t)memory,
		.length = size,
		.maximum_protections = MEMORY_PROT_READ,
		.capability_flags = ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_FLAGS,
		.rights = ZERO_EXPERIMENTAL_REGISTRY_RESULT_TARGET_RIGHTS
			| ZERO_EXPERIMENTAL_REGISTRY_BRANCH_SOURCE_RIGHTS,
	};
	result = backend_syscall(backend,
		ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE,
		(uintptr_t)&descriptor, 0, 0, 0, 0, 0);
	if(result < 0) goto fail;
	backend->result_source = (uint64_t)result;
	*out_source_handle = (uint64_t)result;
	return 0;
fail:
	(void)backend_result_cleanup(backend, false);
	return (int)result;
}

static int backend_result_slice_seal(void *opaque, uint64_t source_handle) {
	zero_experimental_registry_backend_t *backend = opaque;
	if(!backend || !source_handle || source_handle != backend->result_source
			|| !backend->result_memory || !backend->result_allocation_size)
		return -SYSCALL_EINVAL;
	if(!backend->result_memory_sealed) {
		int64_t result = backend_syscall(backend, SYSCALL_MEMORY_SEAL,
			backend->result_memory, 0, backend->result_allocation_size,
			MEMORY_SEAL_NO_WRITE, 0, 0);
		if(result != 0) return (int)result;
		backend->result_memory_sealed = true;
	}
	return backend_result_cleanup(backend, false);
}

static int backend_result_slice_install_prepare(void *opaque,
		uint64_t source_handle, uint64_t target_install_capability,
		uint64_t *out_branch, uint64_t *out_target_handle) {
	return backend_branch_prepare(opaque, source_handle,
		target_install_capability, ZERO_EXPERIMENTAL_REGISTRY_RESULT_TARGET_RIGHTS, 0,
		out_branch, out_target_handle);
}

void zero_experimental_registry_backend_init(zero_experimental_registry_backend_t *backend,
		zero_experimental_registry_syscall_fn syscall, void *syscall_opaque,
		uintptr_t result_scratch_address, size_t result_scratch_capacity) {
	if(!backend) return;
	memset(backend, 0, sizeof(*backend));
	backend->syscall = syscall ? syscall : backend_default_syscall;
	backend->syscall_opaque = syscall_opaque;
	backend->result_scratch_address = result_scratch_address;
	backend->result_scratch_capacity = result_scratch_capacity;
	backend->worker = (registry_worker_backend_t) {
		.endpoint_send = backend_endpoint_send,
		.capability_close = backend_capability_close,
		.capability_branch_prepare = backend_branch_prepare,
		.capability_branch_commit = backend_branch_commit,
		.capability_branch_rollback = backend_branch_rollback,
		.result_slice_create = backend_result_slice_create,
		.result_slice_seal = backend_result_slice_seal,
		.result_slice_install_prepare = backend_result_slice_install_prepare,
	};
}

static bool endpoint_limits_valid(
		const zero_experimental_registry_endpoint_limits_t *limits) {
	if(!limits || limits->reserved != 0 || limits->queue_depth == 0
			|| limits->queue_depth > ZERO_EXPERIMENTAL_REGISTRY_ENDPOINT_MAX_QUEUE_DEPTH
			|| limits->maximum_inline_bytes
				> ZERO_EXPERIMENTAL_REGISTRY_ENDPOINT_MAX_INLINE_BYTES
			|| limits->maximum_attachments
				> ZERO_EXPERIMENTAL_REGISTRY_ENDPOINT_MAX_ATTACHMENTS
			|| limits->maximum_queued_inline_bytes
				> ZERO_EXPERIMENTAL_REGISTRY_ENDPOINT_MAX_QUEUED_INLINE_BYTES
			|| limits->maximum_slice_bytes_per_message
				> ZERO_EXPERIMENTAL_REGISTRY_ENDPOINT_MAX_SLICE_BYTES_PER_MESSAGE
			|| limits->maximum_queued_slice_bytes
				> ZERO_EXPERIMENTAL_REGISTRY_ENDPOINT_MAX_QUEUED_SLICE_BYTES)
		return false;
	if(limits->maximum_inline_bytes != 0
			&& limits->maximum_queued_inline_bytes
				< limits->maximum_inline_bytes)
		return false;
	if(limits->maximum_attachments == 0)
		return limits->maximum_slice_bytes_per_message == 0
			&& limits->maximum_queued_slice_bytes == 0;
	return limits->maximum_slice_bytes_per_message != 0
		&& limits->maximum_queued_slice_bytes
			>= limits->maximum_slice_bytes_per_message;
}

static zero_experimental_registry_endpoint_request_t endpoint_plan_request(
		const zero_experimental_registry_endpoint_limits_t *limits) {
	return (zero_experimental_registry_endpoint_request_t) {
		.limits = *limits,
		.source_rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK,
		.source_flags = ZERO_EXPERIMENTAL_REGISTRY_PUBLICATION_SOURCE_FLAGS,
	};
}

int zero_experimental_registry_publication_endpoint_plan(
		const zero_experimental_registry_endpoint_limits_t *listener_limits,
		zero_experimental_registry_publication_endpoint_plan_t *out_plan) {
	if(!out_plan || !endpoint_limits_valid(listener_limits))
		return -SYSCALL_EINVAL;
	zero_experimental_registry_endpoint_limits_t lease_limits = {
		.queue_depth = 1,
	};
	memset(out_plan, 0, sizeof(*out_plan));
	out_plan->listener = endpoint_plan_request(listener_limits);
	out_plan->lease = endpoint_plan_request(&lease_limits);
	out_plan->provider_listener_rights
		= ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
			| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN | CAP_RIGHT_CLOSE;
	out_plan->provider_lease_rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND
		| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN | CAP_RIGHT_CLOSE;
	return 0;
}
