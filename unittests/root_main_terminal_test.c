#include <kernel/sched.h>
#include <kernel/cpu.h>
#include <sys/syscall.h>
#include <asm/prctl.h>
#include <unistd.h>
#include <setjmp.h>
#include <string.h>
#include "test.h"
extern long syscall(long number, ...);

/* 仅替换不可在host执行的terminal halt；实际EXITED及冻结算法属于scheduler。 */
static jmp_buf stopped;
static bool saw_stop;
static root_terminal_facts_t observed;
static void fixture_release(kobject_t *object) { (void)object; }
static void fixture_process_exit(process_t *process) {
	sched_process_exit_info(process, &(process_exit_info_t){ .status = -7 },
		(root_main_event_t){ .source = ROOT_MAIN_PROCESS_EXIT,
			.status_known = true, .status = -7 });
}
static void fixture_worker_exit(process_t *process) {
	sched_process_exit_info(process, &(process_exit_info_t){
		.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL, .status = 42 },
		(root_main_event_t){ .source = ROOT_MAIN_PROCESS_EXIT,
			.status_known = true, .status = 42 });
}
static void fixture_late_fault(process_t *process) {
	sched_process_exit_info(process, &(process_exit_info_t){
		.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT, .status = -14 },
		(root_main_event_t){ .source = ROOT_MAIN_USER_FAULT,
			.status_known = true, .status = -14 });
}
void root_main_host_terminal_stop(const void *facts) {
	observed = *(const root_terminal_facts_t *)facts;
	saw_stop = true;
	longjmp(stopped, 1);
}

bool root_main_terminal_test(void) {
	static cpu_t cpu;
	memset(&cpu, 0, sizeof(cpu));
	cpu.self = &cpu;
	unsigned long saved_gs;
	TEST_CHECK(syscall(SYS_arch_prctl, ARCH_GET_GS, &saved_gs) == 0);
	TEST_CHECK(syscall(SYS_arch_prctl, ARCH_SET_GS, &cpu) == 0);
	static process_t process;
	static thread_t main;
	memset(&process, 0, sizeof(process));
	memset(&main, 0, sizeof(main));
	main.process = &process;
	main.state = THREAD_INERT;
	main.running_cpu = 0;
	cpu.current_thread = &main;
	process.live_thread_count = 2;
	process.root_occupant = true;
	kobject_init(&main.object, KOBJECT_TYPE_THREAD, fixture_release);
	kobject_init(&process.object, KOBJECT_TYPE_PROCESS, fixture_release);
	ranked_spinlock_init(&process.state_lock, LOCK_RANK_PROCESS_STATE, "root.test");
	/* 使用真实首次READY绑定提交；host只省略不可执行的分页校验设施。 */
	extern int root_main_host_bind(thread_t *thread);
	TEST_CHECK(root_main_host_bind(&main) == 0);
	main.state = THREAD_RUNNING;
	saw_stop = false;
	if(setjmp(stopped) == 0) {
		thread_exit_current_from_interrupt(&(struct intr_regs_frame){0},
			(root_main_event_t){ .source = ROOT_MAIN_THREAD_EXIT });
	}
	bool ok = saw_stop;
	ok = ok && main.state == THREAD_EXITED && process.live_thread_count == 2
		&& !main.exit_accounted && !main.reaper_queued && cpu.lockdep_depth == 0
		&& observed.main.source == ROOT_MAIN_THREAD_EXIT
		&& !observed.main.status_known && !observed.primary_present;
	extern void root_main_host_reset(void);
	root_main_host_reset();
	/* Primary先由非main取得，不得覆盖main独立的bare退出输入。 */
	main.state = THREAD_INERT;
	process.exit_record_frozen = true;
	process.exit_record.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL;
	process.exit_record.status = 42;
	TEST_CHECK(root_main_host_bind(&main) == 0);
	main.state = THREAD_RUNNING;
	saw_stop = false;
	if(setjmp(stopped) == 0)
		thread_exit_current_from_interrupt(&(struct intr_regs_frame){0},
			(root_main_event_t){ .source = ROOT_MAIN_THREAD_EXIT });
	ok = ok && saw_stop && observed.primary_present && observed.primary_status == 42
		&& observed.main.source == ROOT_MAIN_THREAD_EXIT && !observed.main.status_known;
	root_main_host_reset();
	/* Main PROCESS_EXIT在普通process封口/drain前短路，真实primary仍absent。 */
	main.state = THREAD_INERT;
	process.exit_record_frozen = false;
	TEST_CHECK(root_main_host_bind(&main) == 0);
	main.state = THREAD_RUNNING;
	saw_stop = false;
	if(setjmp(stopped) == 0) fixture_process_exit(&process);
	ok = ok && saw_stop && observed.main.source == ROOT_MAIN_PROCESS_EXIT
		&& observed.main.status_known && observed.main.status == -7
		&& !observed.primary_present && !process.exit_completion_pending
		&& cpu.lockdep_depth == 0;
	root_main_host_reset();
	/* 真实非main producer提交DYING/primary；不手工预置退出记录。 */
	static thread_t worker;
	memset(&worker, 0, sizeof(worker));
	worker.process = &process;
	worker.state = THREAD_RUNNING;
	worker.running_cpu = 1;
	main.state = THREAD_INERT;
	process.exit_record_frozen = false;
	process.exit_completion_pending = false;
	process_state_store(&process, PROCESS_ACTIVE);
	kobject_init(&process.object, KOBJECT_TYPE_PROCESS, fixture_release);
	lifetime_anchor_init(&process.lifetime_anchor, &process.object);
	capability_table_init(&process.capabilities, 0);
	ranked_spinlock_init(&process.address_space.futex_range_lock,
		LOCK_RANK_FUTEX_RANGE, "root.futex");
	list_init(&process.address_space.futex_waiters);
	list_init(&process.threads);
	list_init(&process.waiters);
	list_init(&process.exit_completion_node);
	ranked_spinlock_init(&process.address_space.page_table_lock,
		LOCK_RANK_ADDRESS_SPACE, "root.pt");
	ranked_spinlock_init(&process.address_space.lifecycle_lock,
		LOCK_RANK_ADDRESS_SPACE_LIFECYCLE, "root.as");
	TEST_CHECK(root_main_host_bind(&main) == 0);
	main.state = THREAD_RUNNING;
	cpu.current_thread = &worker;
	saw_stop = false;
	fixture_worker_exit(&process);
	TEST_CHECK(!saw_stop && main.state == THREAD_RUNNING);
	fixture_late_fault(&process);
	TEST_CHECK(!saw_stop && main.state == THREAD_RUNNING);
	cpu.current_thread = &main;
	if(setjmp(stopped) == 0)
		thread_exit_current_from_interrupt(&(struct intr_regs_frame){0},
			(root_main_event_t){ .source = ROOT_MAIN_PROCESS_DYING });
	bool producer = saw_stop && observed.primary_present && observed.primary_status == 42
		&& observed.main.source == ROOT_MAIN_PROCESS_EXIT && observed.main.status_known
		&& observed.main.status == 42;
	root_main_host_reset();
	TEST_CHECK(syscall(SYS_arch_prctl, ARCH_SET_GS, saved_gs) == 0);
	TEST_CHECK(producer);
	TEST_CHECK(ok);
	/* 无binding的普通thread仍走原EXITED算法，不触发terminal。 */
	TEST_CHECK(syscall(SYS_arch_prctl, ARCH_SET_GS, &cpu) == 0);
	static thread_t other;
	memset(&other, 0, sizeof(other));
	other.process = &process;
	other.state = THREAD_SUSPENDED;
	other.running_cpu = THREAD_CPU_NONE;
	list_init(&other.reap_queue_node);
	kobject_init(&other.object, KOBJECT_TYPE_THREAD, fixture_release);
	sched_init();
	saw_stop = false;
	int result = thread_terminate_event(&other,
		(root_main_event_t){ .source = ROOT_MAIN_THREAD_TERMINATE });
	bool ordinary = result == 0 && !saw_stop && other.state == THREAD_EXITED;
	TEST_CHECK(ordinary);
	/*
	 * READY + running_cpu!=NONE 是 wait wake 与 switch finish 之间的合法瞬态：
	 * 线程尚未入 ready queue，由原 CPU 在 finish 阶段入队或处理终止。
	 * terminate/suspend 不得把它当作“READY 必在队列里”。
	 */
	static thread_t ready_owned;
	memset(&ready_owned, 0, sizeof(ready_owned));
	ready_owned.process = &process;
	ready_owned.state = THREAD_READY;
	ready_owned.running_cpu = 0;
	list_init(&ready_owned.run_queue_node);
	list_init(&ready_owned.process_node);
	list_init(&ready_owned.reap_queue_node);
	kobject_init(&ready_owned.object, KOBJECT_TYPE_THREAD, fixture_release);
	extern list_node_t cpu_list;
	list_init(&cpu_list);
	TEST_CHECK(syscall(SYS_arch_prctl, ARCH_SET_GS, &cpu) == 0);
	result = thread_terminate_event(&ready_owned,
		(root_main_event_t){ .source = ROOT_MAIN_THREAD_TERMINATE });
	bool deferred_terminate = result == 0 && !saw_stop
		&& ready_owned.terminate_requested
		&& ready_owned.state == THREAD_READY
		&& ready_owned.running_cpu == 0
		&& list_empty(&ready_owned.run_queue_node);
	TEST_CHECK(deferred_terminate);
	static thread_t ready_to_suspend;
	memset(&ready_to_suspend, 0, sizeof(ready_to_suspend));
	ready_to_suspend.process = &process;
	ready_to_suspend.state = THREAD_READY;
	ready_to_suspend.running_cpu = 0;
	list_init(&ready_to_suspend.run_queue_node);
	list_init(&ready_to_suspend.process_node);
	kobject_init(&ready_to_suspend.object, KOBJECT_TYPE_THREAD, fixture_release);
	thread_suspend_token_t token = 0;
	result = thread_suspend(&ready_to_suspend, &token);
	bool deferred_suspend = result == 0 && token != 0 && !saw_stop
		&& ready_to_suspend.state == THREAD_SUSPENDED
		&& ready_to_suspend.running_cpu == 0
		&& list_empty(&ready_to_suspend.run_queue_node);
	TEST_CHECK(deferred_suspend);
	TEST_CHECK(syscall(SYS_arch_prctl, ARCH_SET_GS, saved_gs) == 0);
	return true;
}
