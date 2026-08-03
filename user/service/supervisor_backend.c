#include <zero/runtime.h>
#include <service/experimental/supervisor_backend.h>
#include <zero/experimental/wait.h>

static int64_t backend_default_syscall(void *opaque, uint64_t number,
		uint64_t argument0, uint64_t argument1, uint64_t argument2,
		uint64_t argument3, uint64_t argument4, uint64_t argument5) {
	(void)opaque;
	return zero_syscall6(number, argument0, argument1, argument2, argument3,
		argument4, argument5);
}

void zero_experimental_supervisor_backend_init(
		zero_experimental_supervisor_backend_t *backend,
		zero_experimental_supervisor_syscall_fn syscall, void *syscall_opaque) {
	if(!backend) return;
	*backend = (zero_experimental_supervisor_backend_t) {
		.syscall = syscall ? syscall : backend_default_syscall,
		.syscall_opaque = syscall_opaque,
	};
}

int zero_experimental_supervisor_process_wait_poll(void *context,
		uint64_t process_handle, supervisor_runtime_token_t token,
		uint64_t wait_generation,
		supervisor_exit_record_t *out_record) {
	zero_experimental_supervisor_backend_t *backend = context;
	(void)token;
	(void)wait_generation;
	if(!backend || !backend->syscall || !process_handle || !out_record)
		return -SYSCALL_EINVAL;
	zero_experimental_wait_process_wait_descriptor_t descriptor = {
		.size = sizeof(descriptor),
		.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
		.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK,
		.deadline_ns = 0,
		.wait_token = 0,
	};
	int64_t result = backend->syscall(backend->syscall_opaque,
		ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, process_handle,
		(uintptr_t)&descriptor,
		0, 0, 0, 0);
	if(result == -SYSCALL_EAGAIN || result == -SYSCALL_ETIMEDOUT)
		return SUPERVISOR_RUNTIME_OP_IDLE;
	if(result != 0) return (int)result;
	*out_record = (supervisor_exit_record_t) {
		.record_size = descriptor.exit_record.record_size,
		.record_version = descriptor.exit_record.record_version,
		.reason = descriptor.exit_record.reason,
		.flags = descriptor.exit_record.flags,
		.fault_vector = descriptor.exit_record.fault_vector,
		.status = descriptor.exit_record.status,
		.process_identity = descriptor.exit_record.process_identity,
		.winning_thread_identity =
			descriptor.exit_record.winning_thread_identity,
		.timestamp_ns = descriptor.exit_record.timestamp_ns,
		.fault_address = descriptor.exit_record.fault_address,
		.fault_instruction_pointer =
			descriptor.exit_record.fault_instruction_pointer,
		.audit_cookie = descriptor.exit_record.audit_cookie,
		.reserved = descriptor.exit_record.reserved,
	};
	return SUPERVISOR_RUNTIME_OP_COMPLETE;
}
