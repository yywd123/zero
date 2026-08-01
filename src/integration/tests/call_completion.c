#include "integration_test_framework.h"
#include "integration_test_platform.h"

#include <kernel/call_completion.h>
#include <kernel/capability.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/endpoint.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>
#include <mm/buddy.h>
#include <utils/debug.h>

#define TEST_REAPER_BUDGET 8

incbin_extern(ring3_call_completion);

static int64_t test_call_completion_terminal_core(void) {
	uint64_t page_baseline = buddy_allocated_pages();
	process_t *account_owner = NULL;
	if(process_create(&account_owner) != 0)
		panic("test: call completion account owner create failed");
	resource_account_t *account = account_owner->resource_account;
	call_completion_t *completion = NULL;
	if(call_completion_create(account, &completion) != 0)
		panic("test: call completion create failed");
	if(!call_completion_reply(completion, 41, "ok", 2)
			|| call_completion_cancel(completion))
		panic("test: call completion reply terminal failed");
	call_completion_record_t record;
	if(call_completion_read(completion, &record) != 0
			|| record.terminal != CALL_COMPLETION_REPLIED
			|| record.status != 41 || record.inline_length != 2)
		panic("test: call completion reply read failed");
	call_completion_put(completion);

	bool (*terminals[])(call_completion_t *) = {
		call_completion_cancel,
		call_completion_timeout,
		call_completion_server_dead,
		call_completion_server_dropped,
	};
	for(size_t i = 0; i < sizeof(terminals) / sizeof(terminals[0]); i++) {
		completion = NULL;
		if(call_completion_create(account, &completion) != 0
				|| !terminals[i](completion)
				|| call_completion_reply(completion, 1, NULL, 0))
			panic("test: call completion terminal matrix failed index=%zu", i);
		call_completion_put(completion);
	}
	for(uint32_t pass = 0; pass < 64 && wait_operation_pending(); pass++)
		kernel_reap_deferred(TEST_REAPER_BUDGET);
	if(wait_operation_pending() != 0)
		panic("test: call completion deferred work remained");
	if(!process_begin_exit(account_owner, 0)
			|| process_finalize_if_quiescent(account_owner) != 0)
		panic("test: call completion account owner cleanup failed");
	kobject_put(&account_owner->object);
	kernel_reap_deferred(CAP_TABLE_DEFAULT_QUOTA);
	printk("test: phase6 call/completion exactly-once terminal verified\n");
	return buddy_allocated_pages() == page_baseline ? 0 : -ENOMEM;
}

static int64_t test_call_completion_userspace_abi(void) {
	uint64_t page_baseline = buddy_allocated_pages();
	process_t *caller = NULL;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_call_completion, incbin_sizeof(ring3_call_completion), &caller);
	endpoint_t *endpoint = NULL;
	if(endpoint_create(caller->resource_account, RESOURCE_ENDPOINT_FIXED_BYTES,
			RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
				.queue_depth = 2,
				.maximum_inline_bytes = 8,
				.maximum_queued_inline_bytes = 16,
			}, &endpoint) != 0)
		panic("test: userspace call endpoint create failed");
	cap_handle_t endpoint_handle = CAP_HANDLE_INVALID;
	if(capability_install(&caller->capabilities, endpoint_kobject(endpoint),
			ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_SUBMIT
				| ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE
				| CAP_RIGHT_CLOSE,
			0, &endpoint_handle) != 0)
		panic("test: userspace call endpoint install failed");
	thread->saved_context->regs.rdi = endpoint_handle;
	if(thread_start(thread) != 0)
		panic("test: userspace call thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(caller);
	(void)capability_close(&caller->capabilities, endpoint_handle);
	kobject_put(&caller->object);
	endpoint_put(endpoint);
	for(uint32_t pass = 0; pass < 16
			&& (wait_operation_pending() != 0
				|| buddy_allocated_pages() != page_baseline); pass++)
		kernel_reap_deferred(CAP_TABLE_DEFAULT_QUOTA * 2);
	if(status != 0) return -EINVAL;
	printk("test: phase6 public call ABI verified\n");
	return buddy_allocated_pages() == page_baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t call_completion_tests[] = {
	{ "call_completion_terminal", test_call_completion_terminal_core, 1 },
	{ "call_completion_userspace", test_call_completion_userspace_abi, 1 },
};

const integration_test_suite_t integration_test_call_completion_suite = {
	.name = "call_completion",
	.tests = call_completion_tests,
	.test_count = sizeof(call_completion_tests) / sizeof(call_completion_tests[0]),
};
