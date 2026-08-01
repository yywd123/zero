#include "integration_test_framework.h"
#include "integration_test_platform.h"

#include <kernel/clocksource.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/futex.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <mm/buddy.h>
#include <mm/memory_object.h>
#include <mm/vmem.h>
#include <utils/debug.h>
#include <utils/memutils.h>

incbin_extern(ring3_futex_abi);
incbin_extern(ring3_futex_wait);
incbin_extern(ring3_futex_result);
incbin_extern(ring3_futex_remap);

static int64_t test_futex_abi(void) {
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_futex_abi, incbin_sizeof(ring3_futex_abi), &process);
	if(thread_start(thread) != 0) panic("test: futex ABI start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	if(status != 0) printk("test: futex ABI ring3 status=%ld\n", status);
	return status == 0 ? 0 : -EINVAL;
}

static void wait_for_futex_count(process_t *process, uint32_t count) {
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(process->address_space.futex_waiter_count != count
			&& clocksource_ns() < deadline)
		asm volatile("hlt");
	if(process->address_space.futex_waiter_count != count)
		panic("test: futex waiter count=%u expected=%u",
			process->address_space.futex_waiter_count, count);
}

static int64_t test_futex_fifo_count(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *threads[3];
	threads[0] = integration_test_platform_create_guest_process(
		&__ring3_futex_wait, incbin_sizeof(ring3_futex_wait), &process);
	threads[1] = integration_test_platform_create_additional_thread(process,
		INTEGRATION_TEST_STACK_BASE - INTEGRATION_TEST_STACK_PAGES * MEM_4K);
	threads[2] = integration_test_platform_create_additional_thread(process,
		INTEGRATION_TEST_STACK_BASE - 2 * INTEGRATION_TEST_STACK_PAGES * MEM_4K);
	memory_object_t *shared;
	if(memory_object_create(MEM_4K, &shared) != 0
			|| memory_object_commit(shared) != 0
			|| memory_object_map_fixed(&process->address_space, shared,
				INTEGRATION_TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: futex shared page setup failed");
	volatile uint32_t *words = (void *)vmem_higher_half_from_page(shared->pages[0]);
	words[0] = 1;
	words[4] = UINT32_MAX;
	words[5] = UINT32_MAX;
	words[6] = UINT32_MAX;
	for(uint32_t i = 0; i < 3; i++) {
		if(thread_start(threads[i]) != 0)
			panic("test: futex waiter start failed");
		wait_for_futex_count(process, i + 1);
	}
	if(futex_wake_syscall(process, INTEGRATION_TEST_REMAP_PROBE_VADDR, 2, 0) != 2)
		panic("test: futex wake count failed");
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(words[8 / 4] != 2 && clocksource_ns() < deadline) asm volatile("pause");
	if(words[8 / 4] != 2 || words[4] != 0 || words[5] != 0
			|| words[6] != UINT32_MAX)
		panic("test: futex FIFO selection failed done=%u status=%x/%x/%x",
			words[8 / 4], words[4], words[5], words[6]);
	if(futex_wake_syscall(process, INTEGRATION_TEST_REMAP_PROBE_VADDR, 1, 0) != 1)
		panic("test: futex final wake failed");
	for(uint32_t i = 0; i < 3; i++) kobject_put(&threads[i]->object);
	if(integration_test_platform_wait_process_death(process) != 0)
		panic("test: futex waiter process failed");
	kobject_put(&process->object);
	kobject_put(&shared->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_futex_unmap_remap(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_futex_remap, incbin_sizeof(ring3_futex_remap), &process);
	volatile uint64_t *words;
	memory_object_t *old = integration_test_platform_map_control_page(process,
		&words);
	memory_object_t *result;
	if(memory_object_create(MEM_4K, &result) != 0
			|| memory_object_commit(result) != 0
			|| memory_object_map_fixed(&process->address_space, result,
				INTEGRATION_TEST_REMAP_RESULT_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: futex remap result page setup failed");
	volatile uint64_t *result_words = (void *)vmem_higher_half_from_page(
		result->pages[0]);
	memset((void *)result_words, 0, MEM_4K);
	*(volatile uint32_t *)words = 1;
	if(thread_start(thread) != 0) panic("test: futex unmap start failed");
	wait_for_futex_count(process, 1);
	if(memory_object_unmap_in(old, &process->address_space) != 0)
		panic("test: futex explicit unmap failed");
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(result_words[1] == 0 && clocksource_ns() < deadline) asm volatile("hlt");
	if(result_words[1] != 1 || (int64_t)result_words[0] != -EFAULT
			|| process_state_load(process) != PROCESS_ACTIVE
			|| process->address_space.futex_waiter_count != 0)
		panic("test: futex unmap result not synchronized result=%ld published=%lu",
			(int64_t)result_words[0], result_words[1]);
	memory_object_t *replacement;
	if(memory_object_create(MEM_4K, &replacement) != 0
			|| memory_object_commit(replacement) != 0
			|| memory_object_map_fixed(&process->address_space, replacement,
				INTEGRATION_TEST_REMAP_PROBE_VADDR,
				MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0)
		panic("test: futex same-VA remap failed");
	*(volatile uint32_t *)vmem_higher_half_from_page(replacement->pages[0]) = 1;
	if(process->address_space.futex_waiter_count != 0
			|| futex_wake_syscall(process,
				INTEGRATION_TEST_REMAP_PROBE_VADDR, 1, 0) != 0)
		panic("test: old futex waiter survived same-VA remap");
	result_words[2] = 1;
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	kobject_put(&old->object);
	kobject_put(&result->object);
	kobject_put(&replacement->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return status == -EFAULT && buddy_allocated_pages() == baseline ? 0 : -EINVAL;
}

static int64_t test_futex_address_space_isolation(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *processes[2];
	thread_t *threads[2];
	memory_object_t *objects[2];
	for(uint32_t i = 0; i < 2; i++) {
		threads[i] = integration_test_platform_create_guest_process(
			&__ring3_futex_result, incbin_sizeof(ring3_futex_result),
			&processes[i]);
		volatile uint64_t *words;
		objects[i] = integration_test_platform_map_control_page(processes[i],
			&words);
		*(volatile uint32_t *)words = 1;
		if(thread_start(threads[i]) != 0)
			panic("test: isolated futex start failed");
		wait_for_futex_count(processes[i], 1);
	}
	if(futex_wake_syscall(processes[0], INTEGRATION_TEST_REMAP_PROBE_VADDR,
			1, 0) != 1 || processes[1]->address_space.futex_waiter_count != 1)
		panic("test: private futex crossed address spaces");
	if(futex_wake_syscall(processes[1], INTEGRATION_TEST_REMAP_PROBE_VADDR,
			1, 0) != 1)
		panic("test: isolated futex second wake failed");
	for(uint32_t i = 0; i < 2; i++) {
		if(integration_test_platform_wait_process_death(processes[i]) != 0)
			panic("test: isolated futex waiter failed");
		kobject_put(&threads[i]->object);
		kobject_put(&processes[i]->object);
		kobject_put(&objects[i]->object);
	}
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_futex_death_cleanup(void) {
	uint64_t baseline = buddy_allocated_pages();
	for(uint32_t process_death = 0; process_death < 2; process_death++) {
		process_t *process;
		thread_t *thread = integration_test_platform_create_guest_process(
			&__ring3_futex_result, incbin_sizeof(ring3_futex_result), &process);
		volatile uint64_t *words;
		memory_object_t *object
			= integration_test_platform_map_control_page(process, &words);
		*(volatile uint32_t *)words = 1;
		if(thread_start(thread) != 0) panic("test: futex death start failed");
		wait_for_futex_count(process, 1);
		if(process_death) {
			if(!process_begin_exit(process, 77))
				panic("test: futex process death begin failed");
			sched_terminate_process_threads(process);
		} else if(thread_terminate(thread) != 0) {
			panic("test: futex thread death failed");
		}
		kobject_put(&thread->object);
		uint64_t deadline = clocksource_ns()
			+ 6 * INTEGRATION_TEST_WATCHDOG_TIMEOUT;
		while((process->address_space.futex_waiter_count != 0
				|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 0)
				&& clocksource_ns() < deadline) {
			sched_reschedule_all();
			kernel_reap_deferred(CAP_TABLE_DEFAULT_QUOTA);
			asm volatile("hlt");
		}
		while(process_state_load(process) != PROCESS_DEAD
				&& clocksource_ns() < deadline) {
			kernel_reap_deferred(CAP_TABLE_DEFAULT_QUOTA);
			asm volatile("hlt");
		}
		if(process->address_space.futex_waiter_count != 0
				|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 0
				|| process_state_load(process) != PROCESS_DEAD
				|| (process_death ? process->exit_status != 77
					: process->exit_status != 0))
			panic("test: futex death cleanup failed state=%u threads=%u status=%ld",
				process_state_load(process),
				atomic_load(&process->thread_count, ATOMIC_ACQUIRE),
				process->exit_status);
		kobject_put(&process->object);
		kobject_put(&object->object);
	}
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t tests[] = {
	{ "futex_abi", test_futex_abi, 1 },
	{ "futex_fifo_count", test_futex_fifo_count, 2 },
	{ "futex_unmap_remap", test_futex_unmap_remap, 2 },
	{ "futex_as_isolation", test_futex_address_space_isolation, 2 },
	{ "futex_death_cleanup", test_futex_death_cleanup, 2 },
};

const integration_test_suite_t integration_test_futex_suite = {
	.name = "futex",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
