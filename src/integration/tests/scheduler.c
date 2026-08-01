#include "integration_test_framework.h"
#include "integration_test_platform.h"

#include <kernel/capability.h>
#include <kernel/cpu.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <mm/buddy.h>
#include <utils/debug.h>

incbin_extern(ring3_spin);

static process_t *volatile commit_exit_process;
static volatile uint32_t commit_exit_seen;

void integration_test_scheduler_commit(void) {
	process_t *process = atomic_load(&commit_exit_process, ATOMIC_ACQUIRE);
	if(!process || !per_cpu->sched_next_thread
			|| per_cpu->sched_next_thread->process != process)
		return;
	if(atomic_fetch_add(&commit_exit_seen, 1, ATOMIC_ACQ_REL) != 0) return;
	if(!process_begin_exit(process, -ECANCELED))
		panic("test: commit hook could not begin process exit");
	sched_terminate_process_threads(process);
}

static int64_t test_scheduler_commit_exit(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_spin, incbin_sizeof(ring3_spin), &process);
	atomic_store(&commit_exit_seen, 0, ATOMIC_RELAXED);
	atomic_store(&commit_exit_process, process, ATOMIC_RELEASE);
	if(thread_start(thread) != 0)
		panic("test: commit-exit thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	atomic_store(&commit_exit_process, NULL, ATOMIC_RELEASE);
	if(atomic_load(&commit_exit_seen, ATOMIC_ACQUIRE) != 1)
		panic("test: scheduler commit-exit hook was not reached");
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	if(status == -EAGAIN) return status;
	return status == -ECANCELED && buddy_allocated_pages() == baseline
		? 0 : -EINVAL;
}

static const integration_test_case_t tests[] = {
	{ "sched_commit_exit", test_scheduler_commit_exit, 1 },
};

const integration_test_suite_t integration_test_scheduler_suite = {
	.name = "scheduler",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
