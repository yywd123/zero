#include <kernel/syscall.h>

#include "test.h"

bool syscall_abi_test(void) {
	TEST_CHECK(SYSCALL_ABI_VERSION == 1);
	TEST_CHECK(SYSCALL_THREAD_CREATE_DESCRIPTOR_V1_SIZE == 72);
	TEST_CHECK(sizeof(syscall_thread_create_descriptor_t) == 72);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, size) == 0);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, version) == 4);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, flags) == 6);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, reserved0) == 8);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, process) == 16);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t,
		instruction_pointer) == 24);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, stack_pointer) == 32);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, stack_base) == 40);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, stack_size) == 48);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, rights) == 56);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t,
		capability_flags) == 64);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, reserved1) == 68);

	TEST_CHECK(SYSCALL_PROCESS_STATE_INERT == 1);
	TEST_CHECK(SYSCALL_PROCESS_STATE_ACTIVE == 2);
	TEST_CHECK(SYSCALL_PROCESS_STATE_TERMINATING == 3);
	TEST_CHECK(SYSCALL_PROCESS_STATE_EXITED == 4);
	TEST_CHECK(SYSCALL_THREAD_STATE_INERT == 1);
	TEST_CHECK(SYSCALL_THREAD_STATE_RUNNABLE == 2);
	TEST_CHECK(SYSCALL_THREAD_STATE_RUNNING == 3);
	TEST_CHECK(SYSCALL_THREAD_STATE_BLOCKED == 4);
	TEST_CHECK(SYSCALL_THREAD_STATE_SUSPENDED == 5);
	TEST_CHECK(SYSCALL_THREAD_STATE_EXITED == 6);

	TEST_CHECK(SYSCALL_DEBUG_WRITE == 0);
	TEST_CHECK(SYSCALL_PROCESS_START == 10);
	TEST_CHECK(SYSCALL_THREAD_INSPECT == 24);
	TEST_CHECK(SYSCALL_ENOSYS == 38);
	TEST_CHECK(SYSCALL_ENOTSUP == 95);
	TEST_CHECK(CAP_RIGHT_PROCESS_START_RESERVED == BIT(18));
	TEST_CHECK((CAP_RIGHT_PROCESS_ALL & CAP_RIGHT_PROCESS_START_RESERVED) == 0);
	return true;
}
