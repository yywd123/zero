#include "integration_test_framework.h"
#include "integration_test_platform.h"

#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/endpoint.h>
#include <kernel/process.h>
#include <kernel/resource_domain.h>
#include <kernel/sched.h>
#include <kernel/wait_token_capability.h>
#include <kernel/wait_operation.h>
#include <kernel/waitset_private.h>
#include <mm/buddy.h>
#include <utils/debug.h>

incbin_extern(ring3_waitset);
incbin_extern(ring3_waitset_timeout);
incbin_extern(ring3_waitset_block);

#define TEST_REAPER_BUDGET 8
#define TEST_WAITSET_TIMEOUT TIME_1S

static uint64_t test_resource_usage(resource_account_t *account,
		size_t category) {
	uint64_t usage = UINT64_MAX;
	if(resource_account_read(account, category, &usage, NULL) != 0)
		panic("test: resource usage read failed category=%zu", category);
	return usage;
}

static void test_waitset_wait_until_blocked(thread_t *thread,
		endpoint_t *endpoint) {
	uint64_t deadline = clocksource_ns() + TEST_WAITSET_TIMEOUT;
	while(clocksource_ns() < deadline) {
		endpoint_inspect_t inspect;
		if(endpoint_inspect(endpoint, &inspect) != 0)
			panic("test: waitset endpoint inspect failed");
		if(thread_state_load(thread) == THREAD_BLOCKED
				&& inspect.receive_waiter_count == 1)
			return;
		if(process_state_load(thread->process) == PROCESS_DEAD)
			panic("test: waitset blocker exited status=%ld",
				thread->process->exit_record.status);
		asm volatile("hlt");
	}
	panic("test: waitset blocker did not publish registration state=%u",
		thread_state_load(thread));
}

static void test_waitset_drain(size_t wait_operation_baseline,
		resource_account_t *account, uint64_t waiter_baseline,
		endpoint_t *endpoint) {
	uint64_t deadline = clocksource_ns() + TEST_WAITSET_TIMEOUT;
	while(clocksource_ns() < deadline) {
		endpoint_inspect_t inspect;
		if(endpoint_inspect(endpoint, &inspect) != 0)
			panic("test: waitset cleanup endpoint inspect failed");
		if(wait_operation_pending() == wait_operation_baseline
				&& test_resource_usage(account, RESOURCE_WAITERS) == waiter_baseline
				&& inspect.receive_waiter_count == 0
				&& inspect.send_waiter_count == 0)
			return;
		sched_reschedule_all();
		kernel_reap_deferred(TEST_REAPER_BUDGET);
		asm volatile("hlt");
	}
}

typedef enum test_waitset_block_action {
	TEST_WAITSET_TOKEN_CANCEL,
	TEST_WAITSET_SOURCE_REVOKE,
	TEST_WAITSET_SOURCE_CLOSE,
	TEST_WAITSET_THREAD_DEATH,
} test_waitset_block_action_t;

static int64_t test_waitset_blocked_case(test_waitset_block_action_t action) {
	uint64_t page_baseline = buddy_allocated_pages();
	size_t wait_operation_baseline = wait_operation_pending();
	process_t *caller = NULL;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_waitset_block, incbin_sizeof(ring3_waitset_block), &caller);
	resource_account_t *account = caller->resource_account;
	uint64_t waiter_baseline = test_resource_usage(account, RESOURCE_WAITERS);
	endpoint_t *endpoint = NULL;
	if(endpoint_create(account, RESOURCE_ENDPOINT_FIXED_BYTES,
			RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
				.queue_depth = 1,
				.maximum_inline_bytes = 1,
				.maximum_queued_inline_bytes = 1,
			}, &endpoint) != 0)
		panic("test: blocked waitset endpoint create failed");
	cap_handle_t endpoint_handle = CAP_HANDLE_INVALID;
	uint64_t endpoint_rights = ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE
		| CAP_RIGHT_CLOSE;
	uint32_t endpoint_flags = 0;
	if(action == TEST_WAITSET_SOURCE_REVOKE) {
		endpoint_rights |= CAP_RIGHT_REVOKE;
		endpoint_flags = CAP_ENTRY_REVOCABLE;
	}
	if(capability_install(&caller->capabilities, endpoint_kobject(endpoint),
			endpoint_rights, endpoint_flags, &endpoint_handle) != 0)
		panic("test: blocked waitset endpoint install failed");
	waitset_private_t *waitset = NULL;
	cap_handle_t waitset_handle = CAP_HANDLE_INVALID;
	if(waitset_private_create(account, 1, &waitset) != 0
			|| capability_install(&caller->capabilities,
				waitset_private_kobject(waitset),
				ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL
					| ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT | CAP_RIGHT_CLOSE,
				0, &waitset_handle) != 0)
		panic("test: blocked waitset install failed");
	cap_handle_t token_handle = CAP_HANDLE_INVALID;
	if(action == TEST_WAITSET_TOKEN_CANCEL
			&& wait_token_capability_create(caller,
				CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE,
				0, &token_handle) != 0)
		panic("test: blocked waitset token create failed");

	thread->saved_context->regs.rdi = endpoint_handle;
	thread->saved_context->regs.rsi = token_handle == CAP_HANDLE_INVALID
		? 0 : token_handle;
	thread->saved_context->regs.rdx = action == TEST_WAITSET_SOURCE_REVOKE
		? (uint64_t)(int64_t)-EKEYREVOKED
		: action == TEST_WAITSET_TOKEN_CANCEL
			? (uint64_t)(int64_t)-ECANCELED : 0;
	thread->saved_context->regs.rcx = waitset_handle;
	if(thread_start(thread) != 0)
		panic("test: blocked waitset thread start failed");
	test_waitset_wait_until_blocked(thread, endpoint);

	if(action == TEST_WAITSET_TOKEN_CANCEL) {
		if(wait_token_capability_cancel(caller, token_handle) != 0)
			panic("test: blocked waitset token cancel failed");
	} else if(action == TEST_WAITSET_SOURCE_REVOKE) {
		if(capability_revoke(&caller->capabilities, endpoint_handle) != 0)
			panic("test: blocked waitset source revoke failed");
	} else if(action == TEST_WAITSET_SOURCE_CLOSE) {
		if(capability_close(&caller->capabilities, endpoint_handle) != 0)
			panic("test: blocked waitset source close failed");
		endpoint_handle = CAP_HANDLE_INVALID;
		endpoint_inspect_t inspect;
		if(endpoint_inspect(endpoint, &inspect) != 0
				|| inspect.receive_waiter_count != 1)
			panic("test: source close detached waitset registration");
		if(endpoint_send(endpoint, account, RESOURCE_QUEUED_MESSAGE_BYTES,
				&(endpoint_message_header_t){0}, "x", 1) != 0)
			panic("test: source close waitset wake failed");
	} else if(thread_terminate(thread) != 0) {
		panic("test: blocked waitset thread terminate failed");
	}

	int64_t status = integration_test_platform_wait_process_death(caller);
	if(endpoint_handle != CAP_HANDLE_INVALID)
		(void)capability_close(&caller->capabilities, endpoint_handle);
	if(token_handle != CAP_HANDLE_INVALID)
		(void)capability_close(&caller->capabilities, token_handle);
	(void)capability_close(&caller->capabilities, waitset_handle);
	kobject_put(&thread->object);
	if(status != 0)
		panic("test: blocked waitset guest failed action=%u status=%ld",
			action, status);
	if(action == TEST_WAITSET_THREAD_DEATH) {
		uint64_t deadline = clocksource_ns() + TEST_WAITSET_TIMEOUT;
		while(clocksource_ns() < deadline) {
			endpoint_inspect_t inspect;
			if(endpoint_inspect(endpoint, &inspect) != 0)
				panic("test: thread-death waitset inspect failed");
			if(wait_operation_pending() == wait_operation_baseline
					&& inspect.receive_waiter_count == 0
					&& inspect.send_waiter_count == 0)
				break;
			sched_reschedule_all();
			kernel_reap_deferred(TEST_REAPER_BUDGET);
			asm volatile("hlt");
		}
		if(waitset_private_remove(waitset, 44) != 0)
			panic("test: thread-death waitset registration remained active");
	}
	waitset_private_put(waitset);
	test_waitset_drain(wait_operation_baseline, account, waiter_baseline, endpoint);
	endpoint_inspect_t inspect;
	uint64_t waiter_usage = test_resource_usage(account, RESOURCE_WAITERS);
	size_t wait_operations = wait_operation_pending();
	if(endpoint_inspect(endpoint, &inspect) != 0
			|| inspect.receive_waiter_count != 0
			|| inspect.send_waiter_count != 0
			|| wait_operations != wait_operation_baseline
			|| waiter_usage != waiter_baseline)
		panic("test: blocked waitset stranded registration operation=%zu/%zu "
			"waiters=%lu/%lu endpoint=%u/%u", wait_operations,
			wait_operation_baseline, waiter_usage, waiter_baseline,
			inspect.send_waiter_count, inspect.receive_waiter_count);
	endpoint_put(endpoint);
	kobject_put(&caller->object);
	return integration_test_platform_drain_reclaim_quiescent(page_baseline)
		? 0 : -ENOMEM;
}

static int64_t test_waitset_token_cancel(void) {
	int64_t ret = test_waitset_blocked_case(TEST_WAITSET_TOKEN_CANCEL);
	if(ret == 0) printk("test: phase6 waitset token cancellation verified\n");
	return ret;
}

static int64_t test_waitset_source_capability_lifecycle(void) {
	int64_t ret = test_waitset_blocked_case(TEST_WAITSET_SOURCE_REVOKE);
	if(ret == 0) ret = test_waitset_blocked_case(TEST_WAITSET_SOURCE_CLOSE);
	if(ret == 0)
		printk("test: phase6 waitset source revoke/close verified\n");
	return ret;
}

static int64_t test_waitset_blocked_thread_death(void) {
	int64_t ret = test_waitset_blocked_case(TEST_WAITSET_THREAD_DEATH);
	if(ret == 0) printk("test: phase6 waitset blocked thread death verified\n");
	return ret;
}

static int64_t test_waitset_endpoint_process_sources(void) {
	uint64_t page_baseline = buddy_allocated_pages();
	process_t *target = NULL;
	if(process_create(&target) != 0)
		panic("test: waitset process create failed");
	resource_account_t *account = target->resource_account;
	uint64_t waiter_baseline = test_resource_usage(account, RESOURCE_WAITERS);
	endpoint_t *endpoint = NULL;
	if(endpoint_create(account, RESOURCE_ENDPOINT_FIXED_BYTES,
			RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
				.queue_depth = 2,
				.maximum_inline_bytes = 8,
				.maximum_queued_inline_bytes = 16,
			}, &endpoint) != 0)
		panic("test: waitset endpoint create failed");
	waitset_private_t *waitset = NULL;
	if(waitset_private_create(account, 2, &waitset) != 0
			|| waitset_private_add_endpoint(waitset, 11, endpoint,
				ENDPOINT_WAIT_RECEIVE, NULL) != 0
			|| waitset_private_add_process(waitset, 22, target) != 0)
		panic("test: waitset registration failed");

	waitset_core_wait_t *wait = NULL;
	if(waitset_private_wait_begin(waitset, &wait) != 0)
		panic("test: waitset endpoint wait begin failed");
	if(endpoint_send(endpoint, account, RESOURCE_QUEUED_MESSAGE_BYTES,
			&(endpoint_message_header_t){0}, "x", 1) != 0)
		panic("test: waitset endpoint signal failed");
	for(uint32_t pass = 0; pass < 64 && wait_operation_pending(); pass++)
		kernel_reap_deferred(TEST_REAPER_BUDGET);
	waitset_core_record_t record;
	waitset_core_scan_t scan;
	if(waitset_private_wait_scan(wait, &record, 1, &scan) != 0
			|| scan.record_count != 1 || record.registration_id != 11
			|| waitset_private_wait_end(wait, &scan) != 0)
		panic("test: waitset endpoint scan failed");
	for(uint32_t pass = 0; pass < 64 && wait_operation_pending(); pass++)
		kernel_reap_deferred(TEST_REAPER_BUDGET);
	char payload;
	uint32_t length;
	if(endpoint_receive(endpoint, &payload, 1,
			&(endpoint_message_header_t){0}, &length) != 0)
		panic("test: waitset endpoint consume failed");

	if(waitset_private_wait_begin(waitset, &wait) != 0)
		panic("test: waitset process wait begin failed");
	if(!process_begin_exit(target, 17)
			|| process_finalize_if_quiescent(target) != 0)
		panic("test: waitset process finalization failed");
	for(uint32_t pass = 0; pass < 64 && wait_operation_pending(); pass++)
		kernel_reap_deferred(TEST_REAPER_BUDGET);
	if(waitset_private_wait_scan(wait, &record, 1, &scan) != 0
			|| scan.record_count != 1 || record.registration_id != 22
			|| waitset_private_wait_end(wait, &scan) != 0)
		panic("test: waitset process scan failed");
	for(uint32_t pass = 0; pass < 64 && wait_operation_pending(); pass++)
		kernel_reap_deferred(TEST_REAPER_BUDGET);

	if(waitset_private_remove(waitset, 11) != 0
			|| waitset_private_remove(waitset, 22) != 0)
		panic("test: waitset remove failed");
	waitset_private_put(waitset);
	endpoint_put(endpoint);
	kobject_put(&target->object);
	kernel_reap_deferred(CAP_TABLE_DEFAULT_QUOTA);
	if(wait_operation_pending() != 0
			|| test_resource_usage(account, RESOURCE_WAITERS) != waiter_baseline)
		panic("test: waitset deferred/quota baseline failed");
	printk("test: phase6 waitset Endpoint+Process sources verified\n");
	return buddy_allocated_pages() == page_baseline ? 0 : -ENOMEM;
}

static int64_t test_waitset_userspace_abi(void) {
	uint64_t page_baseline = buddy_allocated_pages();
	process_t *caller = NULL;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_waitset, incbin_sizeof(ring3_waitset), &caller);
	endpoint_t *endpoint = NULL;
	if(endpoint_create(caller->resource_account, RESOURCE_ENDPOINT_FIXED_BYTES,
			RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
				.queue_depth = 1,
				.maximum_inline_bytes = 1,
				.maximum_queued_inline_bytes = 1,
			}, &endpoint) != 0)
		panic("test: userspace waitset endpoint create failed");
	process_t *target = NULL;
	if(process_create(&target) != 0)
		panic("test: userspace waitset target prepare failed");
	cap_handle_t endpoint_handle = CAP_HANDLE_INVALID;
	cap_handle_t process_handle = CAP_HANDLE_INVALID;
	if(capability_install(&caller->capabilities, endpoint_kobject(endpoint),
			ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_CLOSE,
			0, &endpoint_handle) != 0
			|| capability_install(&caller->capabilities, &target->object,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
					| CAP_RIGHT_CLOSE,
				0, &process_handle) != 0)
		panic("test: userspace waitset source capability install failed");
	if(!process_begin_exit(target, 23)
			|| process_finalize_if_quiescent(target) != 0)
		panic("test: userspace waitset target finalization failed");
	if(endpoint_send(endpoint, caller->resource_account,
			RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_message_header_t){0},
			"x", 1) != 0)
		panic("test: userspace waitset endpoint prefill failed");
	thread->saved_context->regs.rdi = endpoint_handle;
	thread->saved_context->regs.rsi = process_handle;
	if(thread_start(thread) != 0)
		panic("test: userspace waitset thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(caller);
	(void)capability_close(&caller->capabilities, endpoint_handle);
	(void)capability_close(&caller->capabilities, process_handle);
	kobject_put(&caller->object);
	kobject_put(&target->object);
	endpoint_put(endpoint);
	kernel_reap_deferred(CAP_TABLE_DEFAULT_QUOTA * 2);
	if(status != 0) return -EINVAL;
	printk("test: phase6 public waitset ABI verified\n");
	return buddy_allocated_pages() == page_baseline ? 0 : -ENOMEM;
}

static int64_t test_waitset_userspace_timeout(void) {
	uint64_t page_baseline = buddy_allocated_pages();
	process_t *caller = NULL;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_waitset_timeout, incbin_sizeof(ring3_waitset_timeout), &caller);
	endpoint_t *endpoint = NULL;
	if(endpoint_create(caller->resource_account, RESOURCE_ENDPOINT_FIXED_BYTES,
			RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
				.queue_depth = 1,
				.maximum_inline_bytes = 1,
				.maximum_queued_inline_bytes = 1,
			}, &endpoint) != 0)
		panic("test: waitset timeout endpoint create failed");
	cap_handle_t endpoint_handle = CAP_HANDLE_INVALID;
	if(capability_install(&caller->capabilities, endpoint_kobject(endpoint),
			ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_CLOSE,
			0, &endpoint_handle) != 0)
		panic("test: waitset timeout endpoint install failed");
	thread->saved_context->regs.rdi = endpoint_handle;
	if(thread_start(thread) != 0)
		panic("test: waitset timeout thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(caller);
	(void)capability_close(&caller->capabilities, endpoint_handle);
	kobject_put(&caller->object);
	endpoint_put(endpoint);
	kernel_reap_deferred(CAP_TABLE_DEFAULT_QUOTA * 2);
	if(status != 0 || wait_operation_pending() != 0) return -EINVAL;
	printk("test: phase6 public waitset blocking timeout verified\n");
	return buddy_allocated_pages() == page_baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t g_waitset_tests[] = {
	{ "waitset_endpoint_process", test_waitset_endpoint_process_sources, 1 },
	{ "waitset_userspace_abi", test_waitset_userspace_abi, 1 },
	{ "waitset_userspace_timeout", test_waitset_userspace_timeout, 1 },
	{ "waitset_token_cancel", test_waitset_token_cancel, 1 },
	{ "waitset_source_capability", test_waitset_source_capability_lifecycle, 1 },
	{ "waitset_blocked_thread_death", test_waitset_blocked_thread_death, 1 },
};

const integration_test_suite_t integration_test_waitset_suite = {
	.name = "selected",
	.tests = g_waitset_tests,
	.test_count = sizeof(g_waitset_tests) / sizeof(g_waitset_tests[0]),
};
