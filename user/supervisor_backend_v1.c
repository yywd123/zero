#include <zero/runtime.h>
#include <zero/supervisor_backend_v1.h>

static int64_t backend_default_syscall(void *opaque, uint64_t number,
		uint64_t argument0, uint64_t argument1, uint64_t argument2,
		uint64_t argument3, uint64_t argument4, uint64_t argument5) {
	(void)opaque;
	return zero_syscall6(number, argument0, argument1, argument2, argument3,
		argument4, argument5);
}

void zero_supervisor_v1_backend_init(zero_supervisor_v1_backend_t *backend,
		zero_supervisor_v1_syscall_fn syscall, void *syscall_opaque) {
	if(!backend) return;
	*backend = (zero_supervisor_v1_backend_t) {
		.syscall = syscall ? syscall : backend_default_syscall,
		.syscall_opaque = syscall_opaque,
	};
}

int zero_supervisor_v1_process_wait_poll(void *context,
		uint64_t process_handle, supervisor_runtime_v1_token_t token,
		syscall_process_exit_record_t *out_record) {
	zero_supervisor_v1_backend_t *backend = context;
	(void)token;
	if(!backend || !backend->syscall || !process_handle || !out_record)
		return -SYSCALL_EINVAL;
	syscall_process_wait_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = SYSCALL_ABI_VERSION,
		.flags = SYSCALL_PROCESS_WAIT_NONBLOCK,
		.deadline_ns = 0,
		.wait_token = 0,
	};
	int64_t result = backend->syscall(backend->syscall_opaque,
		SYSCALL_PROCESS_WAIT, process_handle, (uintptr_t)&descriptor,
		0, 0, 0, 0);
	if(result == -SYSCALL_EAGAIN || result == -SYSCALL_ETIMEDOUT)
		return SUPERVISOR_RUNTIME_V1_OP_IDLE;
	if(result != 0) return (int)result;
	*out_record = descriptor.exit_record;
	return SUPERVISOR_RUNTIME_V1_OP_COMPLETE;
}
