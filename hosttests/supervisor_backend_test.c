#include <stdio.h>

#include <service/experimental/supervisor_backend.h>
#include <zero/experimental/wait.h>

typedef struct fake_syscall {
	int64_t result;
	uint32_t calls;
	uint64_t process_handle;
	zero_experimental_wait_process_wait_descriptor_t descriptor;
	zero_experimental_wait_process_exit_record_t exit_record;
} fake_syscall_t;

static int64_t fake_syscall_call(void *opaque, uint64_t number,
		uint64_t argument0, uint64_t argument1, uint64_t argument2,
		uint64_t argument3, uint64_t argument4, uint64_t argument5) {
	fake_syscall_t *fake = opaque;
	(void)argument2;
	(void)argument3;
	(void)argument4;
	(void)argument5;
	if(number != ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT)
		return -SYSCALL_ENOSYS;
	fake->calls++;
	fake->process_handle = argument0;
	zero_experimental_wait_process_wait_descriptor_t *descriptor =
		(void *)(uintptr_t)argument1;
	fake->descriptor = *descriptor;
	if(fake->result == 0) descriptor->exit_record = fake->exit_record;
	return fake->result;
}

int64_t zero_syscall6(uint64_t number, uint64_t argument0,
		uint64_t argument1, uint64_t argument2, uint64_t argument3,
		uint64_t argument4, uint64_t argument5) {
	(void)number;
	(void)argument0;
	(void)argument1;
	(void)argument2;
	(void)argument3;
	(void)argument4;
	(void)argument5;
	return -SYSCALL_ENOSYS;
}

static int check(bool condition, const char *message) {
	if(condition) return 0;
	fprintf(stderr, "supervisor backend test: %s\n", message);
	return 1;
}

static int idle_result_test(int64_t syscall_result) {
	fake_syscall_t fake = { .result = syscall_result };
	zero_experimental_supervisor_backend_t backend;
	zero_experimental_supervisor_backend_init(&backend, fake_syscall_call, &fake);
	supervisor_exit_record_t record = {0};
	int result = zero_experimental_supervisor_process_wait_poll(&backend, 42,
		(supervisor_runtime_token_t) { .slot = 1, .incarnation = 2 },
		3, &record);
	return check(result == SUPERVISOR_RUNTIME_OP_IDLE && fake.calls == 1,
		"live process poll is one syscall and returns idle")
		|| check(fake.process_handle == 42
			&& fake.descriptor.size == sizeof(fake.descriptor)
			&& fake.descriptor.version == ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH
			&& fake.descriptor.flags
				== ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK
			&& fake.descriptor.deadline_ns == 0
			&& fake.descriptor.wait_token == 0,
			"wait syscall is an unconditional nonblocking probe");
}

static int complete_result_test(void) {
	fake_syscall_t fake = {
		.exit_record = {
			.record_size = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_SIZE,
			.record_version = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION,
			.process_identity = 9001,
		},
	};
	zero_experimental_supervisor_backend_t backend;
	zero_experimental_supervisor_backend_init(&backend, fake_syscall_call, &fake);
	supervisor_exit_record_t record = {0};
	int result = zero_experimental_supervisor_process_wait_poll(&backend, 42,
		(supervisor_runtime_token_t) {0}, 1, &record);
	return check(result == SUPERVISOR_RUNTIME_OP_COMPLETE
		&& record.process_identity == 9001,
		"dead process returns its exit record");
}

int main(void) {
	return idle_result_test(-SYSCALL_EAGAIN)
		|| idle_result_test(-SYSCALL_ETIMEDOUT)
		|| complete_result_test();
}
