#include <zero/runtime.h>

int64_t zero_syscall6(uint64_t number, uint64_t argument0,
		uint64_t argument1, uint64_t argument2, uint64_t argument3,
		uint64_t argument4, uint64_t argument5) {
	register uint64_t r10 asm("r10") = argument3;
	register uint64_t r8 asm("r8") = argument4;
	register uint64_t r9 asm("r9") = argument5;
	register uint64_t rax asm("rax") = number;
	register uint64_t rdi asm("rdi") = argument0;
	register uint64_t rsi asm("rsi") = argument1;
	register uint64_t rdx asm("rdx") = argument2;
	asm volatile("int $0x80" : "+a"(rax)
		: "D"(rdi), "S"(rsi), "d"(rdx), "r"(r10), "r"(r8), "r"(r9)
		: "rcx", "r11", "memory");
	return (int64_t)rax;
}

void *memset(void *destination, int value, size_t size) {
	uint8_t *bytes = destination;
	for(size_t i = 0; i < size; i++) bytes[i] = (uint8_t)value;
	return destination;
}

void *memcpy(void *destination, const void *source, size_t size) {
	uint8_t *out = destination;
	const uint8_t *in = source;
	for(size_t i = 0; i < size; i++) out[i] = in[i];
	return destination;
}

__attribute__((noreturn)) void process_exit(uint64_t status) {
	(void)zero_syscall6(SYSCALL_PROCESS_EXIT, status, 0, 0, 0, 0, 0);
	__builtin_trap();
}

int64_t zero_memory_create(uint64_t size, uint64_t rights, uint64_t flags) {
	return zero_syscall6(SYSCALL_MEMORY_CREATE, size, rights, flags, 0, 0, 0);
}

int64_t zero_memory_map(uint64_t memory, uintptr_t address,
		uint64_t protections) {
	return zero_syscall6(SYSCALL_MEMORY_MAP, memory, address, protections,
		0, 0, 0);
}

int64_t zero_memory_protect(uint64_t memory, uint64_t protections) {
	return zero_syscall6(SYSCALL_MEMORY_PROTECT, memory, protections,
		0, 0, 0, 0);
}

int64_t zero_memory_seal(uint64_t memory, uint64_t offset, uint64_t size,
		uint64_t seals) {
	return zero_syscall6(SYSCALL_MEMORY_SEAL, memory, offset, size, seals,
		0, 0);
}

int64_t zero_memory_map_process(uint64_t memory, uint64_t process,
		uintptr_t address, uint64_t protections) {
	return zero_syscall6(SYSCALL_MEMORY_MAP_PROCESS, memory, process, address,
		protections, 0, 0);
}

int64_t zero_memory_unmap(uint64_t memory) {
	return zero_syscall6(SYSCALL_MEMORY_UNMAP, memory, 0, 0, 0, 0, 0);
}

int64_t zero_process_create_v2(
		const syscall_process_create_v2_descriptor_t *descriptor) {
	return zero_syscall6(SYSCALL_PROCESS_CREATE_V2, (uintptr_t)descriptor,
		0, 0, 0, 0, 0);
}

int64_t zero_process_wait(uint64_t process,
		syscall_process_wait_descriptor_t *descriptor) {
	return zero_syscall6(SYSCALL_PROCESS_WAIT, process, (uintptr_t)descriptor,
		0, 0, 0, 0);
}

int64_t zero_process_terminate(uint64_t process, int64_t status) {
	return zero_syscall6(SYSCALL_PROCESS_TERMINATE, process, (uint64_t)status,
		0, 0, 0, 0);
}

int64_t zero_process_inspect_v2(uint64_t process,
		syscall_process_inspect_v2_descriptor_t *descriptor) {
	return zero_syscall6(SYSCALL_PROCESS_INSPECT_V2, process,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

int64_t zero_thread_create(
		const syscall_thread_create_descriptor_t *descriptor) {
	return zero_syscall6(SYSCALL_THREAD_CREATE, (uintptr_t)descriptor,
		0, 0, 0, 0, 0);
}

int64_t zero_thread_start(uint64_t thread) {
	return zero_syscall6(SYSCALL_THREAD_START, thread, 0, 0, 0, 0, 0);
}

int64_t zero_cap_close(uint64_t handle) {
	return zero_syscall6(SYSCALL_CAP_CLOSE, handle, 0, 0, 0, 0, 0);
}

int64_t zero_cap_duplicate(uint64_t source, uint64_t rights, uint32_t flags) {
	return zero_syscall6(SYSCALL_CAP_DUPLICATE, source, rights, flags, 0, 0, 0);
}

int64_t zero_cap_derive(uint64_t source, uint64_t target_process,
		uint64_t rights, uint32_t flags, uint16_t expected_object_type) {
	return zero_syscall6(SYSCALL_CAP_DERIVE, source, target_process, rights,
		flags, expected_object_type, 0);
}

int64_t zero_cap_revoke(uint64_t handle) {
	return zero_syscall6(SYSCALL_CAP_REVOKE, handle, 0, 0, 0, 0, 0);
}

int64_t zero_memory_slice_create(
		const syscall_memory_slice_create_descriptor_t *descriptor) {
	return zero_syscall6(SYSCALL_MEMORY_SLICE_CREATE, (uintptr_t)descriptor,
		0, 0, 0, 0, 0);
}

int64_t zero_endpoint_create_v2(
		const syscall_endpoint_create_descriptor_v2_t *descriptor) {
	return zero_syscall6(SYSCALL_ENDPOINT_CREATE, (uintptr_t)descriptor,
		0, 0, 0, 0, 0);
}

int64_t zero_endpoint_send(uint64_t endpoint,
		const syscall_endpoint_send_descriptor_t *descriptor) {
	return zero_syscall6(SYSCALL_ENDPOINT_SEND, endpoint,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

int64_t zero_endpoint_receive(uint64_t endpoint,
		syscall_endpoint_receive_descriptor_t *descriptor) {
	return zero_syscall6(SYSCALL_ENDPOINT_RECEIVE, endpoint,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

int64_t zero_endpoint_shutdown(uint64_t endpoint, uint32_t flags) {
	return zero_syscall6(SYSCALL_ENDPOINT_SHUTDOWN, endpoint, flags,
		0, 0, 0, 0);
}

int64_t zero_endpoint_inspect(uint64_t endpoint,
		syscall_endpoint_inspect_descriptor_t *descriptor) {
	return zero_syscall6(SYSCALL_ENDPOINT_INSPECT, endpoint,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

int64_t zero_futex_wait(uint32_t *address, uint32_t expected, uint64_t flags,
		uint64_t deadline_ns, uint64_t wait_token) {
	return zero_syscall6(SYSCALL_FUTEX_WAIT, (uintptr_t)address, expected,
		flags, deadline_ns, wait_token, 0);
}

static uint64_t native_protections(uint32_t protection) {
	switch(protection) {
		case NATIVE_IMAGE_V1_PROT_R: return MEMORY_PROT_READ;
		case NATIVE_IMAGE_V1_PROT_RW:
			return MEMORY_PROT_READ | MEMORY_PROT_WRITE;
		case NATIVE_IMAGE_V1_PROT_RX:
			return MEMORY_PROT_READ | MEMORY_PROT_EXEC;
		default: return 0;
	}
}

static int spawn_process_create(void *opaque, uint64_t audit_cookie,
		uint64_t *out_process) {
	zero_spawn_v1_context_t *context = opaque;
	if(!context || !out_process) return -SYSCALL_EINVAL;
	syscall_process_create_v2_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = SYSCALL_ABI_VERSION,
		.resource_domain = context->resource_domain,
		.rights = context->process_rights,
		.capability_flags = context->process_capability_flags,
		.process_policy_flags = context->process_policy_flags,
		.audit_cookie = audit_cookie,
		.abi_identity = context->abi_identity,
	};
	int64_t handle = zero_process_create_v2(&descriptor);
	if(handle < 0) return (int)handle;
	*out_process = (uint64_t)handle;
	return 0;
}

static int spawn_copy_mapping(zero_spawn_v1_context_t *context,
		uint64_t memory, const void *bytes, size_t size) {
	if(zero_memory_map(memory, context->loader_staging_address,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) return -SYSCALL_EIO;
	memcpy((void *)context->loader_staging_address, bytes, size);
	return 0;
}

static int spawn_segment_create(void *opaque, uint64_t process,
		const void *image_bytes, size_t image_size,
		const native_image_v1_segment_t *segment, uint64_t *out_local_handle) {
	zero_spawn_v1_context_t *context = opaque;
	if(!context || !process || !image_bytes || !segment || !out_local_handle
			|| segment->data_offset > image_size
			|| segment->data_size > image_size - segment->data_offset)
		return -SYSCALL_EINVAL;
	uint64_t protections = native_protections(segment->protection);
	if(protections == 0) return -SYSCALL_EINVAL;
	int64_t memory = zero_memory_create(segment->memory_size,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL
			| CAP_RIGHT_CLOSE, 0);
	if(memory < 0) return (int)memory;
	*out_local_handle = (uint64_t)memory;
	bool locally_mapped = false;
	int error = spawn_copy_mapping(context, (uint64_t)memory,
		(const uint8_t *)image_bytes + segment->data_offset,
		segment->data_size);
	if(error == 0) locally_mapped = true;
	if(error == 0 && segment->data_size < segment->memory_size)
		memset((void *)(context->loader_staging_address + segment->data_size), 0,
			segment->memory_size - segment->data_size);
	if(error == 0 && segment->protection != NATIVE_IMAGE_V1_PROT_RW
			&& zero_memory_protect((uint64_t)memory, MEMORY_PROT_READ) != 0)
		error = -SYSCALL_EIO;
	if(error == 0 && segment->protection == NATIVE_IMAGE_V1_PROT_RX
			&& zero_memory_seal((uint64_t)memory, 0, segment->memory_size,
				MEMORY_SEAL_EXEC_FINAL) != 0) error = -SYSCALL_EIO;
	if(error == 0 && segment->protection == NATIVE_IMAGE_V1_PROT_R
			&& zero_memory_seal((uint64_t)memory, 0, segment->memory_size,
				MEMORY_SEAL_NO_WRITE) != 0) error = -SYSCALL_EIO;
	if(error == 0 && zero_memory_map_process((uint64_t)memory, process,
			segment->virtual_address, protections) != 0) error = -SYSCALL_EIO;
	if(locally_mapped && zero_memory_unmap((uint64_t)memory) != 0) {
		context->loader_staging_memory = (uint64_t)memory;
		if(error == 0) error = -SYSCALL_EIO;
	}
	if(error != 0) {
		if(context->loader_staging_memory != (uint64_t)memory) {
			(void)zero_cap_close((uint64_t)memory);
			*out_local_handle = 0;
		}
		return error;
	}
	context->loader_staging_memory = 0;
	return 0;
}

static int spawn_stack_create(void *opaque, uint64_t process, uint64_t address,
		uint64_t size, uint64_t *out_local_handle) {
	(void)opaque;
	if(!process || !out_local_handle) return -SYSCALL_EINVAL;
	int64_t memory = zero_memory_create(size, CAP_RIGHT_MEMORY_MAP
		| CAP_RIGHT_CLOSE, 0);
	if(memory < 0) return (int)memory;
	*out_local_handle = (uint64_t)memory;
	if(zero_memory_map_process((uint64_t)memory, process, address,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) {
		(void)zero_cap_close((uint64_t)memory);
		*out_local_handle = 0;
		return -SYSCALL_EIO;
	}
	return 0;
}

static int spawn_bootstrap_create(void *opaque, uint64_t process,
		uint64_t address, const void *bytes, size_t size,
		uint64_t *out_local_handle) {
	(void)address;
	zero_spawn_v1_context_t *context = opaque;
	if(!context || !process || !bytes || !out_local_handle)
		return -SYSCALL_EINVAL;
	uint64_t allocation_size = (size + ZERO_PAGE_SIZE - 1)
		& ~(ZERO_PAGE_SIZE - 1);
	int64_t memory = zero_memory_create(allocation_size,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL
			| CAP_RIGHT_CLOSE, 0);
	if(memory < 0) return (int)memory;
	*out_local_handle = (uint64_t)memory;
	bool locally_mapped = false;
	int error = spawn_copy_mapping(context, (uint64_t)memory, bytes, size);
	if(error == 0) locally_mapped = true;
	if(error == 0 && size < allocation_size)
		memset((void *)(context->loader_staging_address + size), 0,
			allocation_size - size);
	if(error != 0) {
		if(locally_mapped) (void)zero_memory_unmap((uint64_t)memory);
		(void)zero_cap_close((uint64_t)memory);
		*out_local_handle = 0;
		return error;
	}
	context->loader_staging_memory = (uint64_t)memory;
	context->bootstrap_memory = (uint64_t)memory;
	context->bootstrap_allocation_size = allocation_size;
	return 0;
}

static int spawn_bootstrap_patch(void *opaque, uint64_t local_handle,
		size_t offset, uint64_t value) {
	zero_spawn_v1_context_t *context = opaque;
	if(!context || local_handle != context->bootstrap_memory
			|| local_handle != context->loader_staging_memory || value == 0
			|| (offset & 7U) != 0
			|| offset > context->bootstrap_allocation_size
			|| context->bootstrap_allocation_size - offset < sizeof(value))
		return -SYSCALL_EINVAL;
	memcpy((void *)(context->loader_staging_address + offset), &value,
		sizeof(value));
	return 0;
}

static int spawn_bootstrap_finalize(void *opaque, uint64_t process,
		uint64_t local_handle, uint64_t address, size_t size) {
	zero_spawn_v1_context_t *context = opaque;
	if(!context || !process || !size || local_handle != context->bootstrap_memory
			|| local_handle != context->loader_staging_memory)
		return -SYSCALL_EINVAL;
	uint64_t allocation_size = context->bootstrap_allocation_size;
	int error = 0;
	if(zero_memory_protect(local_handle, MEMORY_PROT_READ) != 0)
		error = -SYSCALL_EIO;
	if(error == 0 && zero_memory_seal(local_handle, 0, allocation_size,
			MEMORY_SEAL_NO_WRITE) != 0) error = -SYSCALL_EIO;
	if(error == 0 && zero_memory_map_process(local_handle, process, address,
			MEMORY_PROT_READ) != 0) error = -SYSCALL_EIO;
	if(zero_memory_unmap(local_handle) != 0 && error == 0) error = -SYSCALL_EIO;
	if(error == 0) {
		context->loader_staging_memory = 0;
		context->bootstrap_memory = 0;
		context->bootstrap_allocation_size = 0;
	}
	return error;
}

static int spawn_thread_create(void *opaque, uint64_t process, uint64_t entry,
		uint64_t stack_pointer, uint64_t stack_address, uint64_t stack_size,
		uint64_t bootstrap_address, size_t bootstrap_size, uint64_t fs_base,
		uint64_t *out_thread) {
	(void)opaque;
	if(!out_thread) return -SYSCALL_EINVAL;
	syscall_thread_create_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = SYSCALL_THREAD_CREATE_DESCRIPTOR_VERSION_V2,
		.process = process,
		.instruction_pointer = entry,
		.stack_pointer = stack_pointer,
		.stack_base = stack_address,
		.stack_size = stack_size,
		.rights = CAP_RIGHT_THREAD_START | CAP_RIGHT_THREAD_INSPECT
			| CAP_RIGHT_THREAD_TERMINATE | CAP_RIGHT_DUPLICATE
			| CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE,
		.capability_flags = CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE,
		.initial_argument0 = bootstrap_address,
		.initial_argument1 = bootstrap_size,
		.fs_base = fs_base,
	};
	int64_t handle = zero_thread_create(&descriptor);
	if(handle < 0) return (int)handle;
	*out_thread = (uint64_t)handle;
	return 0;
}

static int spawn_cap_install_prepare(void *opaque, uint64_t process,
		uint64_t thread, const spawn_v1_cap_install_t *install,
		uint64_t *out_branch, uint64_t *out_child_handle) {
	(void)opaque;
	if(!install || !out_branch || !out_child_handle
			|| install->operation != SPAWN_V1_CAP_DERIVE)
		return -SYSCALL_EINVAL;
	*out_branch = 0;
	*out_child_handle = 0;
	uint64_t source = install->source_handle;
	if(install->source == SPAWN_V1_CAP_SOURCE_PROCESS_SELF) source = process;
	else if(install->source == SPAWN_V1_CAP_SOURCE_THREAD_SELF) source = thread;
	int64_t branch = zero_cap_duplicate(source,
		install->rights | CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE
			| CAP_RIGHT_CLOSE,
		install->capability_flags | CAP_ENTRY_DELEGATABLE
			| CAP_ENTRY_REVOCABLE);
	if(branch < 0) return (int)branch;
	*out_branch = (uint64_t)branch;
	int64_t child_handle = zero_cap_derive((uint64_t)branch, process,
		install->rights,
		install->capability_flags | CAP_ENTRY_REVOCABLE,
		install->expected_object_type);
	if(child_handle < 0) return (int)child_handle;
	*out_child_handle = (uint64_t)child_handle;
	return 0;
}

static int spawn_cap_branch_commit(void *opaque, uint64_t branch) {
	(void)opaque;
	return (int)zero_cap_close(branch);
}

static int spawn_cap_branch_rollback(void *opaque, uint64_t branch,
		bool *revoke_complete) {
	(void)opaque;
	if(!revoke_complete) return -SYSCALL_EINVAL;
	if(!*revoke_complete) {
		int error = (int)zero_cap_revoke(branch);
		if(error != 0) return error;
		*revoke_complete = true;
	}
	int error = (int)zero_cap_close(branch);
	return error == 0 || error == -SYSCALL_EBADF
		|| error == -SYSCALL_EKEYREVOKED ? 0 : error;
}

static int spawn_process_inspect(void *opaque, uint64_t process,
		uint64_t *out_identity) {
	(void)opaque;
	if(!out_identity) return -SYSCALL_EINVAL;
	syscall_process_inspect_v2_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = SYSCALL_PROCESS_INSPECT_V2_DESCRIPTOR_VERSION,
	};
	int64_t error = zero_process_inspect_v2(process, &descriptor);
	if(error != 0) return (int)error;
	*out_identity = descriptor.process_identity;
	return descriptor.state == SYSCALL_PROCESS_STATE_INERT ? 0 : -SYSCALL_EBUSY;
}

static int spawn_thread_start(void *opaque, uint64_t thread) {
	(void)opaque;
	return (int)zero_thread_start(thread);
}

static int spawn_process_terminate(void *opaque, uint64_t process) {
	(void)opaque;
	return (int)zero_process_terminate(process, -1);
}

static int spawn_process_wait(void *opaque, uint64_t process) {
	(void)opaque;
	syscall_process_wait_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = SYSCALL_ABI_VERSION,
		.deadline_ns = UINT64_MAX,
	};
	return (int)zero_process_wait(process, &descriptor);
}

static int spawn_local_close(void *opaque, spawn_v1_resource_type_t type,
		uint64_t handle) {
	(void)type;
	zero_spawn_v1_context_t *context = opaque;
	if(context && context->loader_staging_memory == handle) {
		int error = (int)zero_memory_unmap(handle);
		if(error != 0) return error;
		context->loader_staging_memory = 0;
	}
	return (int)zero_cap_close(handle);
}

const spawn_v1_ops_t zero_spawn_v1_syscall_ops = {
	.process_create = spawn_process_create,
	.segment_create = spawn_segment_create,
	.stack_create = spawn_stack_create,
	.bootstrap_create = spawn_bootstrap_create,
	.bootstrap_patch = spawn_bootstrap_patch,
	.bootstrap_finalize = spawn_bootstrap_finalize,
	.thread_create = spawn_thread_create,
	.cap_install_prepare = spawn_cap_install_prepare,
	.cap_branch_commit = spawn_cap_branch_commit,
	.cap_branch_rollback = spawn_cap_branch_rollback,
	.process_inspect = spawn_process_inspect,
	.thread_start = spawn_thread_start,
	.process_terminate = spawn_process_terminate,
	.process_wait = spawn_process_wait,
	.local_close = spawn_local_close,
};
