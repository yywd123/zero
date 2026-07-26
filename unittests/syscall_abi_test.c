#include <kernel/syscall.h>

#include "test.h"

bool syscall_abi_test(void) {
	TEST_CHECK(SYSCALL_ABI_VERSION == 1);
	TEST_CHECK(SYSCALL_THREAD_CREATE_DESCRIPTOR_V1_SIZE == 72);
	TEST_CHECK(SYSCALL_THREAD_CREATE_DESCRIPTOR_V2_SIZE == 96);
	TEST_CHECK(sizeof(syscall_thread_create_descriptor_t) == 96);
	TEST_CHECK(alignof(syscall_thread_create_descriptor_t) == 8);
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
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t,
		initial_argument0) == 72);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t,
		initial_argument1) == 80);
	TEST_CHECK(offsetof(syscall_thread_create_descriptor_t, fs_base) == 88);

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
	TEST_CHECK(SYSCALL_MEMORY_SLICE_CREATE == 25);
	TEST_CHECK(SYSCALL_ENDPOINT_CREATE == 26);
	TEST_CHECK(SYSCALL_ENDPOINT_SEND == 27);
	TEST_CHECK(SYSCALL_ENDPOINT_RECEIVE == 28);
	TEST_CHECK(SYSCALL_ENDPOINT_SHUTDOWN == 29);
	TEST_CHECK(SYSCALL_ENDPOINT_INSPECT == 30);
	TEST_CHECK(SYSCALL_WAIT_TOKEN_CREATE == 31);
	TEST_CHECK(SYSCALL_WAIT_CANCEL == 32);
	TEST_CHECK(SYSCALL_FUTEX_WAIT == 33);
	TEST_CHECK(SYSCALL_FUTEX_WAKE == 34);
	TEST_CHECK(SYSCALL_RESOURCE_DOMAIN_CREATE == 35);
	TEST_CHECK(SYSCALL_PROCESS_CREATE_V2 == 36);
	TEST_CHECK(SYSCALL_PROCESS_WAIT == 37);
	TEST_CHECK(SYSCALL_CLOCK_MONOTONIC == 38);
	TEST_CHECK(SYSCALL_PROCESS_INSPECT_V2 == 39);
	TEST_CHECK(SYSCALL_ENOSYS == 38);
	TEST_CHECK(SYSCALL_ENOTSUP == 95);
	TEST_CHECK(SYSCALL_EAGAIN == 11);
	TEST_CHECK(SYSCALL_EMSGSIZE == 90);
	TEST_CHECK(SYSCALL_ECANCELED == 125);
	TEST_CHECK(CAP_RIGHT_PROCESS_START_RESERVED == BIT(18));
	TEST_CHECK((CAP_RIGHT_PROCESS_ALL & CAP_RIGHT_PROCESS_START_RESERVED) == 0);
	TEST_CHECK(KOBJECT_TYPE_MEMORY_OBJECT == 1);
	TEST_CHECK(KOBJECT_TYPE_PROCESS == 2);
	TEST_CHECK(KOBJECT_TYPE_THREAD == 3);
	TEST_CHECK(KOBJECT_TYPE_MEMORY_SLICE == 4);
	TEST_CHECK(KOBJECT_TYPE_ENDPOINT == 5);
	TEST_CHECK(KOBJECT_TYPE_WAIT_TOKEN == 6);
	TEST_CHECK(KOBJECT_TYPE_RESOURCE_DOMAIN == 7);
	TEST_CHECK(KOBJECT_TYPE_LAST == 7);
	TEST_CHECK(CAP_RIGHT_MEMORY_CREATE_SLICE == BIT(7));
	TEST_CHECK(CAP_RIGHT_ENDPOINT_SEND == BIT(32));
	TEST_CHECK(CAP_RIGHT_ENDPOINT_RECEIVE == BIT(33));
	TEST_CHECK(CAP_RIGHT_ENDPOINT_SHUTDOWN == BIT(34));
	TEST_CHECK(CAP_RIGHT_ENDPOINT_INSPECT == BIT(35));
	TEST_CHECK(CAP_RIGHT_WAIT_BIND == BIT(36));
	TEST_CHECK(CAP_RIGHT_WAIT_CANCEL == BIT(37));
	TEST_CHECK(CAP_RIGHT_PROCESS_WAIT == BIT(38));
	TEST_CHECK(CAP_RIGHT_RESOURCE_DOMAIN_CREATE_CHILD == BIT(39));
	TEST_CHECK(CAP_RIGHT_RESOURCE_DOMAIN_CREATE_PROCESS == BIT(40));
	TEST_CHECK(CAP_RIGHT_RESOURCE_DOMAIN_CREATE_ENDPOINT == BIT(41));
	TEST_CHECK(CAP_RIGHT_PROCESS_BIND_LIFETIME == BIT(42));
	TEST_CHECK((CAP_RIGHT_MEMORY_SLICE_ALL & CAP_RIGHT_MEMORY_SEAL) == 0);
	TEST_CHECK((CAP_RIGHT_MEMORY_SLICE_ALL
		& CAP_RIGHT_MEMORY_CREATE_SLICE) == 0);
	TEST_CHECK(sizeof(syscall_process_inspect_v2_descriptor_t) == 64);
	TEST_CHECK(alignof(syscall_process_inspect_v2_descriptor_t) == 8);
	TEST_CHECK(offsetof(syscall_process_inspect_v2_descriptor_t, state) == 16);
	TEST_CHECK(offsetof(syscall_process_inspect_v2_descriptor_t,
		process_identity) == 24);
	TEST_CHECK(offsetof(syscall_process_inspect_v2_descriptor_t,
		audit_cookie) == 32);
	TEST_CHECK(offsetof(syscall_process_inspect_v2_descriptor_t,
		reserved2) == 40);

	TEST_CHECK(sizeof(syscall_memory_slice_create_descriptor_t) == 56);
	TEST_CHECK(offsetof(syscall_memory_slice_create_descriptor_t,
		parent_memory) == 16);
	TEST_CHECK(offsetof(syscall_memory_slice_create_descriptor_t, rights) == 48);
	TEST_CHECK(sizeof(syscall_endpoint_create_descriptor_t) == 64);
	TEST_CHECK(sizeof(syscall_endpoint_create_descriptor_v2_t) == 80);
	TEST_CHECK(offsetof(syscall_endpoint_create_descriptor_t, queue_depth) == 16);
	TEST_CHECK(offsetof(syscall_endpoint_create_descriptor_t, rights) == 48);
	TEST_CHECK(sizeof(syscall_endpoint_send_descriptor_t) == 80);
	TEST_CHECK(offsetof(syscall_endpoint_send_descriptor_t, deadline_ns) == 16);
	TEST_CHECK(offsetof(syscall_endpoint_send_descriptor_t,
		attachments_offset) == 64);
	TEST_CHECK(sizeof(syscall_endpoint_attachment_t) == 32);
	TEST_CHECK(offsetof(syscall_endpoint_attachment_t, operation) == 20);
	TEST_CHECK(sizeof(syscall_endpoint_receive_descriptor_t) == 88);
	TEST_CHECK(offsetof(syscall_endpoint_receive_descriptor_t,
		inline_capacity) == 32);
	TEST_CHECK(offsetof(syscall_endpoint_receive_descriptor_t,
		transaction_tag) == 48);
	TEST_CHECK(offsetof(syscall_endpoint_receive_descriptor_t,
		required_size) == 80);
	TEST_CHECK(sizeof(syscall_endpoint_attachment_result_t) == 24);
	TEST_CHECK(offsetof(syscall_endpoint_attachment_result_t,
		object_type) == 16);
	TEST_CHECK(sizeof(syscall_endpoint_inspect_descriptor_t) == 64);
	TEST_CHECK(offsetof(syscall_endpoint_inspect_descriptor_t,
		lifecycle) == 16);
	TEST_CHECK(offsetof(syscall_endpoint_inspect_descriptor_t,
		state_sequence) == 56);
	TEST_CHECK(sizeof(syscall_wait_token_create_descriptor_t) == 32);
	TEST_CHECK(offsetof(syscall_wait_token_create_descriptor_t, rights) == 16);
	TEST_CHECK(sizeof(syscall_resource_domain_create_descriptor_t) == 136);
	TEST_CHECK(offsetof(syscall_resource_domain_create_descriptor_t,
		parent_domain) == 16);
	TEST_CHECK(offsetof(syscall_resource_domain_create_descriptor_t,
		rights) == 104);
	TEST_CHECK(sizeof(syscall_process_create_v2_descriptor_t) == 64);
	TEST_CHECK(offsetof(syscall_process_create_v2_descriptor_t,
		resource_domain) == 16);
	TEST_CHECK(sizeof(syscall_process_exit_record_t) == 80);
	TEST_CHECK(alignof(syscall_process_exit_record_t) == 8);
	TEST_CHECK(offsetof(syscall_process_exit_record_t, reason) == 6);
	TEST_CHECK(offsetof(syscall_process_exit_record_t, status) == 16);
	TEST_CHECK(offsetof(syscall_process_exit_record_t,
		process_identity) == 24);
	TEST_CHECK(offsetof(syscall_process_exit_record_t, timestamp_ns) == 40);
	TEST_CHECK(offsetof(syscall_process_exit_record_t, fault_address) == 48);
	TEST_CHECK(offsetof(syscall_process_exit_record_t, audit_cookie) == 64);
	TEST_CHECK(sizeof(syscall_process_wait_descriptor_t) == 112);
	TEST_CHECK(alignof(syscall_process_wait_descriptor_t) == 8);
	TEST_CHECK(offsetof(syscall_process_wait_descriptor_t, deadline_ns) == 16);
	TEST_CHECK(offsetof(syscall_process_wait_descriptor_t, wait_token) == 24);
	TEST_CHECK(offsetof(syscall_process_wait_descriptor_t, exit_record) == 32);
	TEST_CHECK(SYSCALL_PROCESS_EXIT_REASON_NORMAL == 1);
	TEST_CHECK(SYSCALL_PROCESS_EXIT_REASON_TERMINATED == 2);
	TEST_CHECK(SYSCALL_PROCESS_EXIT_REASON_USER_FAULT == 3);
	TEST_CHECK(SYSCALL_PROCESS_EXIT_REASON_LAST_THREAD == 4);
	TEST_CHECK(SYSCALL_PROCESS_EXIT_REASON_CONSTRUCTION == 5);
	return true;
}
