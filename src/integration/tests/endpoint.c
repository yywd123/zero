#include <integration/framework.h>
#include <integration/platform.h>

#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/endpoint.h>
#include <kernel/endpoint_capability.h>
#include <kernel/integration_test.h>
#include <kernel/process.h>
#include <kernel/resource_domain.h>
#include <kernel/sched.h>
#include <kernel/wait_token.h>
#include <mm/buddy.h>
#include <mm/memory_object.h>
#include <kernel/panic.h>

incbin_extern(ring3_phase3_nonblocking);
incbin_extern(ring3_endpoint_wait);
incbin_extern(ring3_thread_exit);

static int64_t test_phase3_nonblocking(void) {
	static uint32_t attachment_claimed;
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_phase3_nonblocking, incbin_sizeof(ring3_phase3_nonblocking),
		&process);
	thread->saved_context->regs.rdi = __atomic_exchange_n(&attachment_claimed, 1,
		__ATOMIC_ACQ_REL) == 0;
	if(thread_start(thread) != 0)
		panic("test: phase3 nonblocking thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	if(status != 0)
		printk("test: phase3 nonblocking exit status=%ld reason=%u flags=%x\n",
			status, process->exit_record.reason, process->exit_record.flags);
	kobject_put(&process->object);
	return status == 0 ? 0 : -EINVAL;
}

typedef enum {
	ENDPOINT_BLOCK_RECEIVE_WAKE,
	ENDPOINT_BLOCK_SEND_WAKE,
	ENDPOINT_BLOCK_EXPIRED,
	ENDPOINT_BLOCK_FUTURE,
	ENDPOINT_BLOCK_CANCEL,
	ENDPOINT_BLOCK_SHUTDOWN,
	ENDPOINT_BLOCK_OWNER_DEATH,
	ENDPOINT_BLOCK_RECEIVE_RETRY,
} endpoint_block_case_t;

static void wait_for_endpoint_waiter(endpoint_t *endpoint, bool sender) {
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	endpoint_inspect_t inspect;
	do {
		if(endpoint_inspect(endpoint, &inspect) != 0)
			panic("test: endpoint waiter inspect failed");
		if(sender ? inspect.send_waiter_count == 1
				: inspect.receive_waiter_count == 1)
			return;
		asm volatile("hlt");
	} while(clocksource_ns() < deadline);
	panic("test: endpoint waiter did not publish send=%u receive=%u",
		inspect.send_waiter_count, inspect.receive_waiter_count);
}

static int64_t run_endpoint_block_case(endpoint_block_case_t test_case) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_endpoint_wait, incbin_sizeof(ring3_endpoint_wait), &process);
	volatile uint64_t *control;
	memory_object_t *control_object
		= integration_test_platform_map_control_page(process, &control);
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 8,
		.maximum_queued_inline_bytes = 8,
	};
	endpoint_t *endpoint;
	if(endpoint_create(process->resource_account, PROCESS_RESOURCE_ENDPOINT_FIXED,
			PROCESS_RESOURCE_QUEUED_MESSAGE, &limits, &endpoint) != 0
			|| endpoint_bind_owner(endpoint, process) != 0)
		panic("test: blocking endpoint setup failed");
	cap_handle_t endpoint_handle;
	if(capability_install(&process->capabilities, endpoint_kobject(endpoint),
			ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_MASK, 0, &endpoint_handle) != 0)
		panic("test: blocking endpoint install failed");
	control[0] = endpoint_handle;
	control[1] = UINT64_MAX;
	control[2] = 0;
	control[3] = test_case == ENDPOINT_BLOCK_SEND_WAKE ? 2
		: test_case == ENDPOINT_BLOCK_RECEIVE_RETRY ? 3 : 1;

	wait_token_object_t *token = NULL;
	if(test_case == ENDPOINT_BLOCK_EXPIRED) control[1] = 0;
	if(test_case == ENDPOINT_BLOCK_FUTURE)
		control[1] = clocksource_ns() + TIME_1MS;
	if(test_case == ENDPOINT_BLOCK_CANCEL) {
		cap_handle_t token_handle;
		if(wait_token_object_create(&token) != 0
				|| capability_install(&process->capabilities, &token->object,
					CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL | CAP_RIGHT_CLOSE,
					0, &token_handle) != 0)
			panic("test: blocking endpoint token setup failed");
		control[2] = token_handle;
	}

	endpoint_message_header_t header = {
		.transaction_tag = 0x1234,
		.user_cookie = 0x5678,
		.opcode = 9,
	};
	if(test_case == ENDPOINT_BLOCK_SEND_WAKE
			|| test_case == ENDPOINT_BLOCK_RECEIVE_RETRY) {
		if(endpoint_send(endpoint, process->resource_account,
				PROCESS_RESOURCE_QUEUED_MESSAGE, &header, "wake", 4) != 0)
			panic("test: blocking endpoint prefill failed");
	}
	if(thread_start(thread) != 0) panic("test: blocking endpoint start failed");

	if(test_case == ENDPOINT_BLOCK_RECEIVE_WAKE) {
		wait_for_endpoint_waiter(endpoint, false);
		if(endpoint_send(endpoint, process->resource_account,
				PROCESS_RESOURCE_QUEUED_MESSAGE, &header, "wake", 4) != 0)
			panic("test: blocking receive wake failed");
	} else if(test_case == ENDPOINT_BLOCK_SEND_WAKE) {
		wait_for_endpoint_waiter(endpoint, true);
		char payload[8];
		uint32_t length;
		if(endpoint_receive(endpoint, payload, sizeof(payload), &header,
				&length) != 0 || length != 4)
			panic("test: blocking send wake failed");
	} else if(test_case == ENDPOINT_BLOCK_CANCEL) {
		wait_for_endpoint_waiter(endpoint, false);
		if(wait_token_object_cancel(token) != 0)
			panic("test: blocking endpoint cancel failed");
	} else if(test_case == ENDPOINT_BLOCK_SHUTDOWN) {
		wait_for_endpoint_waiter(endpoint, false);
		if(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_SEND) != 0)
			panic("test: blocking endpoint shutdown failed");
	} else if(test_case == ENDPOINT_BLOCK_OWNER_DEATH) {
		wait_for_endpoint_waiter(endpoint, false);
		if(endpoint_owner_dead(endpoint) != 0)
			panic("test: blocking endpoint owner death failed");
	}

	int64_t status = integration_test_platform_wait_process_death(process);
	int64_t expected = test_case == ENDPOINT_BLOCK_EXPIRED
		|| test_case == ENDPOINT_BLOCK_FUTURE ? -ETIMEDOUT
		: test_case == ENDPOINT_BLOCK_CANCEL ? -ECANCELED
		: test_case == ENDPOINT_BLOCK_SHUTDOWN
			|| test_case == ENDPOINT_BLOCK_OWNER_DEATH ? -EOBJCLOSED : 0;
	endpoint_inspect_t inspect;
	if(endpoint_inspect(endpoint, &inspect) != 0
			|| inspect.send_waiter_count != 0 || inspect.receive_waiter_count != 0)
		panic("test: blocking endpoint waiter leak");
	if(token) wait_token_object_put(token);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	kobject_put(&control_object->object);
	endpoint_put(endpoint);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return status == expected && buddy_allocated_pages() == baseline ? 0 : -EINVAL;
}

static int64_t test_endpoint_blocking(void) {
	for(endpoint_block_case_t test_case = ENDPOINT_BLOCK_RECEIVE_WAKE;
			test_case <= ENDPOINT_BLOCK_RECEIVE_RETRY; test_case++)
		if(run_endpoint_block_case(test_case) != 0) return -EINVAL;
	return 0;
}

static int64_t test_endpoint_owner_last_thread_exit(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *owner;
	thread_t *owner_thread = integration_test_platform_create_guest_process(
		&__ring3_thread_exit, incbin_sizeof(ring3_thread_exit), &owner);
	process_t *waiter;
	thread_t *waiter_thread = integration_test_platform_create_guest_process(
		&__ring3_endpoint_wait, incbin_sizeof(ring3_endpoint_wait), &waiter);
	volatile uint64_t *control;
	memory_object_t *control_object
		= integration_test_platform_map_control_page(waiter, &control);
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 8,
		.maximum_queued_inline_bytes = 8,
	};
	endpoint_t *endpoint;
	if(endpoint_create(owner->resource_account,
			PROCESS_RESOURCE_ENDPOINT_FIXED, PROCESS_RESOURCE_QUEUED_MESSAGE,
			&limits, &endpoint) != 0
			|| endpoint_bind_owner(endpoint, owner) != 0)
		panic("test: endpoint last-thread owner setup failed");
	cap_handle_t endpoint_handle;
	if(capability_install(&waiter->capabilities, endpoint_kobject(endpoint),
			ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE, 0,
			&endpoint_handle) != 0)
		panic("test: endpoint last-thread waiter install failed");
	control[0] = endpoint_handle;
	control[1] = UINT64_MAX;
	control[2] = 0;
	control[3] = 1;
	if(thread_start(waiter_thread) != 0)
		panic("test: endpoint last-thread waiter start failed");
	wait_for_endpoint_waiter(endpoint, false);
	if(thread_start(owner_thread) != 0)
		panic("test: endpoint last-thread owner start failed");
	int64_t owner_status = integration_test_platform_wait_process_death(owner);
	int64_t waiter_status = integration_test_platform_wait_process_death(waiter);
	endpoint_inspect_t inspect;
	if(endpoint_inspect(endpoint, &inspect) != 0
			|| inspect.send_waiter_count != 0
			|| inspect.receive_waiter_count != 0
			|| !(inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: endpoint last-thread waiter leak or owner shutdown missing");
	kobject_put(&owner_thread->object);
	kobject_put(&waiter_thread->object);
	kobject_put(&owner->object);
	kobject_put(&waiter->object);
	kobject_put(&control_object->object);
	endpoint_put(endpoint);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return owner_status == 0 && waiter_status == -EOBJCLOSED
		&& buddy_allocated_pages() == baseline ? 0 : -EINVAL;
}

static uint64_t resource_usage(resource_account_t *account, size_t category) {
	uint64_t usage = UINT64_MAX;
	if(resource_account_read(account, category, &usage, NULL) != 0)
		panic("test: phase4 resource usage read failed category=%zu", category);
	return usage;
}

static int64_t test_phase4_resource_endpoint_faults(void) {
	uint64_t baseline = buddy_allocated_pages();
	resource_domain_t *root = NULL;
	resource_domain_t *domain = NULL;
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = 16;
	quotas[RESOURCE_CHILD_DOMAINS] = 1;
	quotas[RESOURCE_PROCESSES] = 2;
	quotas[RESOURCE_ENDPOINT_FIXED_BYTES] = 4096;
	quotas[RESOURCE_QUEUED_MESSAGE_BYTES] = 4096;
	if(resource_domain_create_root(&root) != 0
			|| resource_domain_create_child(root, quotas, 0, &domain) != 0)
		panic("test: phase4 fault resource setup failed");
	resource_domain_t *held_domain = NULL;
	resource_domain_t *rejected_domain = NULL;
	if(resource_domain_create_child(domain, quotas, 0, &held_domain) != 0)
		panic("test: phase4 child quota fill failed");
	uint64_t child_baseline = resource_usage(&domain->account,
		RESOURCE_CHILD_DOMAINS);
	if(resource_domain_create_child(domain, quotas, 0, &rejected_domain) != -EDQUOT
			|| rejected_domain
			|| resource_usage(&domain->account, RESOURCE_CHILD_DOMAINS)
				!= child_baseline)
		panic("test: phase4 child quota rollback failed");
	integration_test_phase4_fault_hit(PHASE4_FAULT_RESOURCE_CHILD_QUOTA);
	process_t *owner = NULL;
	process_t *installer = NULL;
	process_t *rejected_process = NULL;
	if(process_create_in_domain(domain, 0, &owner) != 0
			|| process_create_in_domain(domain, 0, &installer) != 0)
		panic("test: phase4 fault process setup failed");
	uint64_t process_usage = resource_usage(&domain->account, RESOURCE_PROCESSES);
	if(process_create_in_domain(domain, 0, &rejected_process) != -EDQUOT
			|| rejected_process
			|| resource_usage(&domain->account, RESOURCE_PROCESSES) != process_usage)
		panic("test: phase4 process quota rollback failed");
	integration_test_phase4_fault_hit(PHASE4_FAULT_RESOURCE_PROCESS_QUOTA);
	uint64_t fixed_baseline = resource_usage(&domain->account,
		RESOURCE_ENDPOINT_FIXED_BYTES);
	for(uint32_t point = TEST_ENDPOINT_FAULT_DOMAIN;
			point <= TEST_ENDPOINT_FAULT_CAP_INSTALL; point++) {
		if(endpoint_test_fault_transaction(installer, &domain->account, owner,
				point) != -ENOMEM)
			panic("test: endpoint construction rollback failed point=%u", point);
		kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
		if(resource_usage(&domain->account, RESOURCE_ENDPOINT_FIXED_BYTES)
				!= fixed_baseline || owner->lifetime_anchor.subscriber_count != 0)
			panic("test: endpoint construction rollback leaked point=%u", point);
	}
	if(!process_begin_exit(owner, 0) || process_finalize_if_quiescent(owner) != 0
			|| !process_begin_exit(installer, 0)
			|| process_finalize_if_quiescent(installer) != 0)
		panic("test: phase4 fault process cleanup failed");
	kobject_put(&owner->object);
	kobject_put(&installer->object);
	kobject_put(&held_domain->object);
	kobject_put(&domain->object);
	kobject_put(&root->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t tests[] = {
	{ "phase3_nonblocking", test_phase3_nonblocking, 1 },
	{ "endpoint_blocking", test_endpoint_blocking, 2 },
	{ "endpoint_owner_exit", test_endpoint_owner_last_thread_exit, 2 },
	{ "phase4_faults", test_phase4_resource_endpoint_faults, 1 },
};

const integration_test_suite_t integration_test_endpoint_suite = {
	.name = "endpoint",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
