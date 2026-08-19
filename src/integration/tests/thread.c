#include <integration/framework.h>
#include <integration/platform.h>

#include <kernel/address_space_mapping.h>
#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/integration_test.h>
#include <kernel/process.h>
#include <kernel/resource_account.h>
#include <kernel/sched.h>
#include <mm/buddy.h>
#include <kernel/memory_capability.h>
#include <mm/vmem.h>
#include <utils/debug.h>

incbin_extern(ring3_thread_context);
incbin_extern(ring3_thread_exit);
incbin_extern(ring3_spin);

static volatile uint32_t thread_create_fault;

static thread_t *create_thread_guest(const void *image, size_t image_size,
		process_t **process_out) {
	return integration_test_platform_create_guest_process_full(image, image_size,
		process_out, false, NULL, false);
}

void integration_test_thread_fault_arm(uint32_t point) {
	atomic_store(&thread_create_fault, point, ATOMIC_RELEASE);
}

bool integration_test_thread_fault(uint32_t point, process_t *process) {
	uint32_t expected = point;
	if(!atomic_compare_exchange_strong(&thread_create_fault, &expected, 0,
			ATOMIC_ACQ_REL, ATOMIC_RELAXED))
		return false;
	if(point == TEST_THREAD_CREATE_FAULT_PROCESS_DYING
			&& !process_begin_exit(process, -ECANCELED))
		panic("test: could not inject process DYING thread-create revalidation");
	integration_test_phase4_fault_hit(point == TEST_THREAD_CREATE_FAULT_KERNEL_STACK
		? PHASE4_FAULT_THREAD_STACK : PHASE4_FAULT_THREAD_REVALIDATE);
	return true;
}

static int64_t test_thread_context(void) {
	process_t *process;
	thread_t *thread = create_thread_guest(
		&__ring3_thread_context, incbin_sizeof(ring3_thread_context), &process);
	thread->saved_context->regs.rdi = UINT64_C(0x1122334455667788);
	thread->saved_context->regs.rsi = UINT64_C(0x8877665544332211);
	thread->user_fs_base = INTEGRATION_TEST_STACK_BASE;
	uintptr_t stack_phys;
	if(address_space_translate(&process->address_space,
			INTEGRATION_TEST_STACK_BASE, &stack_phys) != 0)
		panic("test: thread construction TLS stack translation failed");
	*(uint64_t *)vmem_higher_half(stack_phys) = UINT64_C(0xa5a55a5adeadbeef);
	if(thread_start(thread) != 0)
		panic("test: thread construction TLS start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	if(status == 0 && (process->exit_record.reason
			!= ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
			|| process->exit_record.status != 0))
		status = -EINVAL;
	kobject_put(&process->object);
	return status == 0 ? 0 : -EINVAL;
}

static int64_t test_multithread(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *first = create_thread_guest(
		&__ring3_thread_exit, incbin_sizeof(ring3_thread_exit), &process);
	thread_t *second = integration_test_platform_create_additional_thread(process,
		INTEGRATION_TEST_STACK_BASE - INTEGRATION_TEST_STACK_PAGES * MEM_4K);

	thread_suspend_token_t token_a, token_b;
	if(thread_suspend(first, &token_a) != 0
			|| thread_suspend(first, &token_b) != 0
			|| thread_start(first) != 0
			|| first->state != THREAD_SUSPENDED
			|| thread_start(second) != 0
			|| thread_resume(first, token_a) != 0
			|| first->state != THREAD_SUSPENDED
			|| thread_resume(first, token_a) != -ESTALE
			|| thread_resume(first, token_b) != 0)
		panic("test: multithread suspend probe failed");
	kobject_put(&first->object);
	kobject_put(&second->object);

	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	if(status == -EAGAIN) return -EAGAIN;
	if(status != 0) return -EINVAL;
	return integration_test_platform_drain_reclaim(baseline) ? 0 : -ENOMEM;
}

static int64_t test_remote_stop(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = create_thread_guest(
		&__ring3_spin, incbin_sizeof(ring3_spin), &process);

	if(thread_start(thread) != 0)
		panic("test: remote_stop thread_start failed");
	kobject_put(&thread->object);
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(thread) != THREAD_RUNNING
			&& clocksource_ns() < deadline)
		asm volatile("pause");
	if(thread_state_load(thread) != THREAD_RUNNING)
		panic("test: remote_stop thread never ran");

	thread_suspend_token_t token;
	if(thread_suspend(thread, &token) != 0
			|| thread_state_load(thread) != THREAD_SUSPENDED
			|| thread->running_cpu != THREAD_CPU_NONE
			|| thread_resume(thread, token) != 0
			|| thread_terminate(thread) != 0)
		panic("test: remote_stop suspend/resume/terminate failed");

	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	if(status == -EAGAIN) return -EAGAIN;
	if(status != 0) return -EINVAL;
	return integration_test_platform_drain_reclaim(baseline) ? 0 : -ENOMEM;
}

static int64_t test_thread_reap_while_address_space_resident(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *resident = create_thread_guest(
		&__ring3_spin, incbin_sizeof(ring3_spin), &process);
	thread_t *exiting = integration_test_platform_create_additional_thread(process,
		INTEGRATION_TEST_STACK_BASE - INTEGRATION_TEST_STACK_PAGES * MEM_4K);

	if(thread_start(exiting) != 0)
		panic("test: exiting thread_start failed");
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(exiting) != THREAD_RUNNING
			&& clocksource_ns() < deadline)
		asm volatile("pause");
	if(thread_start(resident) != 0)
		panic("test: resident thread_start failed");
	deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(resident) != THREAD_RUNNING
			&& clocksource_ns() < deadline)
		asm volatile("pause");
	if(thread_state_load(resident) != THREAD_RUNNING)
		panic("test: resident thread did not run");
	int terminate = thread_terminate(exiting);
	if(terminate != 0 && terminate != -EPIPE)
		panic("test: exiting thread terminate failed");

	deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(exiting) != THREAD_DEAD
			&& clocksource_ns() < deadline) {
		kernel_reap_deferred(INTEGRATION_TEST_REAPER_BUDGET);
		asm volatile("hlt");
	}
	if(thread_state_load(exiting) != THREAD_DEAD)
		panic("test: exited thread remained bound to address-space residency");
	if(thread_state_load(resident) != THREAD_RUNNING)
		panic("test: address-space resident thread stopped before reap");

	kobject_put(&exiting->object);
	if(thread_terminate(resident) != 0)
		panic("test: resident thread terminate failed");
	kobject_put(&resident->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	if(status == -EAGAIN) return status;
	if(status != 0) return -EINVAL;
	return integration_test_platform_drain_reclaim(baseline) ? 0 : -ENOMEM;
}

static int64_t test_inert_thread_capability_close(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *initial = create_thread_guest(
		&__ring3_spin, incbin_sizeof(ring3_spin), &process);

	cap_handle_t process_handle;
	uint64_t process_rights =
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
		| CAP_RIGHT_CLOSE;
	if(capability_install(&process->capabilities, &process->object,
			process_rights, 0, &process_handle) != 0)
		panic("test: failed to install self process capability");

	thread_start_context_t context = {
		.instruction_pointer = INTEGRATION_TEST_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - INTEGRATION_TEST_STACK_ALIGNMENT,
		.stack_base = INTEGRATION_TEST_STACK_BASE,
		.stack_size = INTEGRATION_TEST_STACK_PAGES * MEM_4K,
	};
	cap_handle_t thread_handle;
	if(thread_capability_create(process, process_handle, &context,
			ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT
				| CAP_RIGHT_CLOSE, 0, &thread_handle) != 0
			|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 2
			|| capability_close(&process->capabilities, thread_handle) != 0)
		panic("test: inert thread capability close prepare failed");

	/* Reap is intentionally delayed while the zero-reference inert thread is linked. */
	if(!process_begin_exit(process, 0))
		panic("test: inert close/terminate begin exit failed");
	sched_terminate_process_threads(process);
	if(capability_close(&process->capabilities, process_handle) != 0)
		panic("test: failed to close self process capability");
	kobject_put(&initial->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	if(status != 0) return -EINVAL;
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_thread_start_revalidates_context(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = create_thread_guest(
		&__ring3_spin, incbin_sizeof(ring3_spin), &process);
	if(process_state_load(process) != PROCESS_INERT
			|| process_start(process) != -ENOTSUP
			|| address_space_unmap_first(&process->address_space) != 0
			|| thread_start(thread) != -EFAULT
			|| process_state_load(process) != PROCESS_INERT)
		panic("test: thread start accepted stale entry mapping");
	if(!process_begin_exit(process, 0) || thread_terminate(thread) != 0)
		panic("test: stale entry cleanup failed");
	kobject_put(&thread->object);
	if(integration_test_platform_wait_process_death(process) != 0)
		panic("test: stale entry process did not retire");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);

	thread = integration_test_platform_create_guest_process_full(&__ring3_spin,
		incbin_sizeof(ring3_spin), &process, true, NULL, false);
	int protect_ret = memory_capability_protect(process, cap_handle_make(2, 1),
		MEMORY_PROT_READ);
	int start_ret = thread_start(thread);
	if(protect_ret != 0 || start_ret != -EFAULT
			|| process_state_load(process) != PROCESS_INERT)
		panic("test: thread start accepted stale stack mapping protect=%d start=%d",
			protect_ret, start_ret);
	if(!process_begin_exit(process, 0) || thread_terminate(thread) != 0)
		panic("test: stale stack cleanup failed");
	kobject_put(&thread->object);
	if(integration_test_platform_wait_process_death(process) != 0)
		panic("test: stale stack process did not retire");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_thread_capability_install_failure_reap(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *target;
	thread_t *initial = create_thread_guest(
		&__ring3_spin, incbin_sizeof(ring3_spin), &target);
	process_t *caller;
	if(process_create(&caller) != 0)
		panic("test: failed-install caller create failed");

	caller->capabilities.quota = 1;
	cap_handle_t process_handle;
	if(capability_install(&caller->capabilities, &target->object,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD
				| CAP_RIGHT_CLOSE,
			0, &process_handle) != 0)
		panic("test: failed-install process capability failed");
	thread_start_context_t context = {
		.instruction_pointer = INTEGRATION_TEST_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - INTEGRATION_TEST_STACK_ALIGNMENT,
		.stack_base = INTEGRATION_TEST_STACK_BASE,
		.stack_size = INTEGRATION_TEST_STACK_PAGES * MEM_4K,
	};
	uint64_t thread_usage_baseline;
	if(resource_account_read(target->resource_account, RESOURCE_THREADS,
			&thread_usage_baseline, NULL) != 0)
		panic("test: failed to read thread usage baseline");
	cap_handle_t rejected = CAP_HANDLE_INVALID;
	if(thread_capability_create(caller, process_handle, &context,
			ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT, 0,
			&rejected) != -EDQUOT || rejected != CAP_HANDLE_INVALID)
		panic("test: thread capability install failure not reported");
	integration_test_phase4_fault_hit(PHASE4_FAULT_THREAD_CAP_INSTALL);

	kernel_reap_deferred(INTEGRATION_TEST_REAPER_BUDGET);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);
	uint64_t thread_usage;
	if(resource_account_read(target->resource_account, RESOURCE_THREADS,
			&thread_usage, NULL) != 0
			|| thread_usage != thread_usage_baseline
			|| atomic_load(&target->thread_count, ATOMIC_ACQUIRE) != 1)
		panic("test: failed thread publication leaked process membership");
	if(capability_close(&caller->capabilities, process_handle) != 0
			|| !process_begin_exit(caller, 0)
			|| process_finalize_if_quiescent(caller) != 0)
		panic("test: failed-install caller cleanup failed");
	kobject_put(&caller->object);

	if(!process_begin_exit(target, 0) || thread_terminate(initial) != 0)
		panic("test: failed-install target cleanup failed");
	kobject_put(&initial->object);
	if(integration_test_platform_wait_process_death(target) != 0)
		panic("test: failed-install target did not retire");
	kobject_put(&target->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_thread_create_failure_unwind(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *initial = create_thread_guest(
		&__ring3_spin, incbin_sizeof(ring3_spin), &process);
	thread_start_context_t context = {
		.instruction_pointer = INTEGRATION_TEST_CODE_VADDR,
		.stack_pointer = USER_VADDR_MAX - INTEGRATION_TEST_STACK_ALIGNMENT,
		.stack_base = INTEGRATION_TEST_STACK_BASE,
		.stack_size = INTEGRATION_TEST_STACK_PAGES * MEM_4K,
	};
	uint64_t usage_baseline;
	if(resource_account_read(process->resource_account, RESOURCE_THREADS,
			&usage_baseline, NULL) != 0)
		panic("test: failed to read create unwind baseline");

	thread_t *rejected = NULL;
	integration_test_thread_create_fault_arm(TEST_THREAD_CREATE_FAULT_KERNEL_STACK);
	if(thread_create(process, &context, &rejected) != -ENOMEM || rejected)
		panic("test: kernel stack failure injection did not fail create");
	uint64_t usage;
	if(resource_account_read(process->resource_account, RESOURCE_THREADS,
			&usage, NULL) != 0 || usage != usage_baseline)
		panic("test: kernel stack failure leaked thread charge");
	kernel_reap_deferred(INTEGRATION_TEST_REAPER_BUDGET);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);

	integration_test_thread_create_fault_arm(TEST_THREAD_CREATE_FAULT_PROCESS_DYING);
	if(thread_create(process, &context, &rejected) != -EPERM || rejected
			|| process_state_load(process) != PROCESS_DYING)
		panic("test: process DYING revalidation injection did not fail create");
	if(resource_account_read(process->resource_account, RESOURCE_THREADS,
			&usage, NULL) != 0 || usage != usage_baseline
			|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 1)
		panic("test: process DYING revalidation leaked thread ownership");
	kernel_reap_deferred(INTEGRATION_TEST_REAPER_BUDGET);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA);

	if(thread_terminate(initial) != 0)
		panic("test: create unwind process cleanup failed");
	kobject_put(&initial->object);
	if(integration_test_platform_wait_process_death(process) != -ECANCELED)
		panic("test: create unwind process did not retire");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t tests[] = {
	{ "thread_context", test_thread_context, 1 },
	{ "multithread", test_multithread, 1 },
	{ "remote_stop", test_remote_stop, 2 },
	{ "thread_reap_resident", test_thread_reap_while_address_space_resident, 2 },
	{ "inert_cap_close", test_inert_thread_capability_close, 1 },
	{ "start_revalidate", test_thread_start_revalidates_context, 1 },
	{ "cap_install_fail", test_thread_capability_install_failure_reap, 1 },
	{ "thread_create_unwind", test_thread_create_failure_unwind, 1 },
};

const integration_test_suite_t integration_test_thread_suite = {
	.name = "thread",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
