#include <integration/framework.h>
#include <integration/platform.h>

#include <kernel/address_space_mapping.h>
#include <kernel/capability.h>
#include <kernel/intr.h>
#include <kernel/log.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <mm/buddy.h>
#include <kernel/panic.h>

incbin_extern(ring3_spin);
incbin_extern(ring3_fault);

static int64_t test_fault_dead_reclaim(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_fault, incbin_sizeof(ring3_fault), &process);
	if(thread_start(thread) != 0) panic("test: fault thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	/* fault记录只确认触发路径；终态与回收由私有生产状态独立判断。 */
	bool fault_valid = status == -INTERRUPT_VECTOR_PAGE_FAULT
		&& process->exit_record.reason
			== ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT
		&& process->exit_record.fault_vector == INTERRUPT_VECTOR_PAGE_FAULT
		&& process->exit_record.fault_address == UINT64_C(0xffff800000000000)
		&& process->exit_record.fault_instruction_pointer != 0;
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
		&& !process->address_space.pgd
		&& list_empty(&process->address_space.mappings)
		&& !process->resource_account;
	if(!fault_valid || !dead_valid)
		printk("test: fault-dead postcondition fault=%u dead=%u state=%u as=%u "
			"threads=%u refs=%u pgd=%p\n", fault_valid, dead_valid,
			process_state_load(process), address_space_state_load(&process->address_space),
			atomic_load(&process->thread_count, ATOMIC_ACQUIRE),
			atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE),
			(void *)process->address_space.pgd);
	/* creator引用保持退出记录可读；释放后才核deferred backing回到基线。 */
	kobject_put(&process->object);
	if(!integration_test_platform_drain_reclaim(baseline)) return -ENOMEM;
	return fault_valid && dead_valid ? 0 : -EINVAL;
}

typedef struct construction_nested_exit {
	process_t *publishing;
	process_t *nested;
	bool called;
} construction_nested_exit_t;

static void construction_probe_release(kobject_t *object) { (void)object; }

static lifetime_death_result_t construction_nested_owner_died(
		kobject_t *subscriber, void *context) {
	(void)subscriber;
	construction_nested_exit_t *probe = context;
	if(probe->publishing->exit_completion_construction_token
			|| !probe->publishing->exit_completion_pending
			|| process_begin_exit(probe->publishing, 91)
			|| !process_begin_exit(probe->nested, 19))
		panic("test: construction nested completion ownership violated");
	probe->called = true;
	return LIFETIME_DEATH_COMPLETE;
}

static int64_t test_inert_process_terminate(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *construction_owner = NULL;
	process_t *construction_child = NULL;
	cap_handle_t construction_child_handle = CAP_HANDLE_INVALID;
	if(process_create(&construction_owner) != 0
			|| process_capability_create(construction_owner,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
					| CAP_RIGHT_CLOSE, 0, &construction_child_handle) != 0
			|| process_capability_lookup(construction_owner,
				construction_child_handle,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
				&construction_child) != 0)
		panic("test: construction owner setup failed");
	if(!process_begin_exit(construction_owner, 0))
		panic("test: construction owner exit failed");
	if(process_state_load(construction_child) == PROCESS_INERT
			|| construction_child->exit_record.reason
				!= ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_CONSTRUCTION
			|| construction_child->exit_status != -ECANCELED)
		panic("test: construction owner death did not abort child");
	if(integration_test_platform_wait_process_death(construction_child)
			!= -ECANCELED)
		panic("test: construction child did not reach DEAD");
	kobject_put(&construction_child->object);
	kobject_put(&construction_owner->object);

	construction_owner = NULL;
	construction_child = NULL;
	construction_child_handle = CAP_HANDLE_INVALID;
	if(process_create(&construction_owner) != 0
			|| process_capability_create(construction_owner,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
					| CAP_RIGHT_CLOSE, 0, &construction_child_handle) != 0
			|| process_capability_lookup(construction_owner,
				construction_child_handle,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
				&construction_child) != 0)
		panic("test: construction commit setup failed");
	kobject_t *construction_token = NULL;
	irq_flags_t construction_flags = ranked_spinlock_acquire(
		&construction_child->state_lock);
	bool construction_committed = process_construction_commit_locked(
		construction_child, &construction_token);
	ranked_spinlock_release(&construction_child->state_lock,
		construction_flags);
	if(!construction_committed || !construction_token)
		panic("test: construction commit failed");
	kobject_put(construction_token);
	if(!process_begin_exit(construction_owner, 0)
			|| process_state_load(construction_child) != PROCESS_INERT)
		panic("test: committed child followed owner death");
	if(!process_begin_exit(construction_child, 0))
		panic("test: committed child cleanup failed");
	process_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	kobject_put(&construction_child->object);
	kobject_put(&construction_owner->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);

	/* claim 后、completion 前的重复调用不得抢走现有 token 引用。 */
	if(process_create(&construction_owner) != 0
			|| process_capability_create(construction_owner,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
					| CAP_RIGHT_CLOSE, 0, &construction_child_handle) != 0
			|| process_capability_lookup(construction_owner, construction_child_handle,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
				&construction_child) != 0)
		panic("test: pending construction setup failed");
	list_node_t completions, duplicate;
	list_init(&completions);
	list_init(&duplicate);
	process_exit_info_t pending_info = {
		.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED,
		.status = 73,
	};
	process_t *nested = NULL;
	if(process_create(&nested) != 0)
		panic("test: nested construction process setup failed");
	kobject_t subscriber;
	lifetime_subscription_t subscription;
	kobject_init(&subscriber, KOBJECT_TYPE_INTERNAL_PROCESS_CONSTRUCTION,
		construction_probe_release);
	lifetime_subscription_init(&subscription);
	construction_nested_exit_t probe = {
		.publishing = construction_child, .nested = nested,
	};
	if(lifetime_anchor_bind(&construction_child->lifetime_anchor, &subscription,
			&subscriber, construction_nested_owner_died, &probe) != 0)
		panic("test: nested construction subscription setup failed");
	if(!process_begin_exit_info_deferred(construction_child, &pending_info,
			&completions)) panic("test: pending construction claim failed");
	kobject_t *pending_token = construction_child->exit_completion_construction_token;
	if(!pending_token || pending_token->strong_refs != 1
			|| construction_child->construction_token
			|| !construction_child->exit_completion_pending
			|| process_begin_exit_info_deferred(construction_child, &pending_info,
				&duplicate) || !list_empty(&duplicate)
			|| construction_child->exit_completion_construction_token != pending_token
			|| process_finalize_if_quiescent(construction_child) != -EBUSY)
		panic("test: duplicate construction claim stole completion");
	process_complete_exit_deferred(&completions);
	if(construction_child->exit_completion_construction_token
			|| construction_child->exit_completion_pending || !probe.called)
		panic("test: construction completion retained token");
	kobject_put(&subscriber);
	if(process_finalize_if_quiescent(nested) != 0)
		panic("test: nested construction process cleanup failed");
	kobject_put(&nested->object);
	process_retire(construction_child);
	if(integration_test_platform_wait_process_death(construction_child) != 73
			|| !process_begin_exit(construction_owner, 0))
		panic("test: pending construction cleanup failed");
	kobject_put(&construction_child->object);
	kobject_put(&construction_owner->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);

	/* 真正的 create/bind token：scheduler claim 不能在 sched_lock 下 last-put。 */
	if(process_create(&construction_owner) != 0
			|| process_capability_create(construction_owner,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
					| CAP_RIGHT_CLOSE, 0, &construction_child_handle) != 0
			|| process_capability_lookup(construction_owner,
				construction_child_handle,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
				&construction_child) != 0)
		panic("test: deferred construction setup failed");
	if(!sched_process_exit_info(construction_child, &(process_exit_info_t) {
			.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED,
			.status = 73,
		}, (root_main_event_t){ .source = ROOT_MAIN_PROCESS_TERMINATE,
			.status_known = true, .status = 73 })
			|| construction_child->construction_token
			|| construction_child->exit_completion_pending
			|| construction_owner->lifetime_anchor.subscriber_count != 0
			|| sched_process_exit_info(construction_child, &(process_exit_info_t) {
				.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED,
				.status = 74,
			}, (root_main_event_t){0})
			|| construction_child->exit_status != 73)
		panic("test: deferred construction ownership violated");
	/* scheduler claim 本身不 enqueue 无 thread 的 process，调用者负责 retire。 */
	process_retire(construction_child);
	if(integration_test_platform_wait_process_death(construction_child) != 73
			|| !process_begin_exit(construction_owner, 0))
		panic("test: deferred construction cleanup failed");
	kobject_put(&construction_child->object);
	kobject_put(&construction_owner->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);

	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_spin, incbin_sizeof(ring3_spin), &process);
	cap_handle_t process_handle;
	cap_handle_t thread_handle;
	if(capability_install(&process->capabilities, &process->object,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
				| CAP_RIGHT_CLOSE, 0, &process_handle) != 0
			|| capability_install(&process->capabilities, &thread->object,
				ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT
					| CAP_RIGHT_CLOSE, 0, &thread_handle) != 0
			|| !address_space_try_reserve_operation(&process->address_space))
		panic("test: lifecycle gate capability setup failed");
	if(!process_begin_exit(process, 0))
		panic("test: inert process terminate did not begin exit");
	kobject_t *lookup = NULL;
	if(capability_lookup(&process->capabilities, process_handle,
			KOBJECT_TYPE_PROCESS,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
			&lookup) != -EOBJCLOSED || lookup
			|| capability_lookup_inspect(&process->capabilities, process_handle,
				KOBJECT_TYPE_PROCESS,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
				&lookup) != 0 || !lookup)
		panic("test: process closing gate violated");
	kobject_put(lookup);
	lookup = NULL;
	sched_terminate_process_threads(process);
	if(capability_lookup(&process->capabilities, thread_handle,
			KOBJECT_TYPE_THREAD,
			ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT,
			&lookup) != -EOBJCLOSED || lookup
			|| capability_lookup_inspect(&process->capabilities, thread_handle,
				KOBJECT_TYPE_THREAD,
				ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT,
				&lookup) != 0 || !lookup)
		panic("test: thread closing gate violated");
	kobject_put(lookup);
	if(capability_close(&process->capabilities, thread_handle) != 0
			|| capability_close(&process->capabilities, process_handle) != 0)
		panic("test: lifecycle gate capability cleanup failed");
	address_space_release_active(&process->address_space);
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&process->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	if(status != 0) return -EINVAL;
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_dead_process_inspect_and_operation_gate(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *observer;
	process_t *target;
	if(process_create(&observer) != 0 || process_create(&target) != 0)
		panic("test: inspect process creation failed");
	cap_handle_t handle;
	if(capability_install(&observer->capabilities, &target->object,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
				| CAP_RIGHT_CLOSE, 0, &handle) != 0)
		panic("test: inspect capability install failed");
	if(!address_space_try_reserve_operation(&target->address_space)
			|| !process_begin_exit(target, 37)
			|| process_finalize_if_quiescent(target) != -EBUSY)
		panic("test: address-space operation did not block finalization");
	address_space_release_active(&target->address_space);
	process_reap(CAP_TABLE_DEFAULT_QUOTA);
	if(process_state_load(target) != PROCESS_DEAD)
		panic("test: target did not finalize after operation release");
	process_t *inspected = NULL;
	if(process_capability_lookup(observer, handle,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
			&inspected) != -EOBJCLOSED || inspected)
		panic("test: live lookup accepted DEAD process");
	if(process_capability_lookup_inspect(observer, handle,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
			&inspected) != 0 || process_state_load(inspected) != PROCESS_DEAD
			|| inspected->exit_status != 37)
		panic("test: inspect lookup rejected DEAD process record");
	kobject_put(&inspected->object);
	if(capability_close(&observer->capabilities, handle) != 0)
		panic("test: inspect capability close failed");
	kobject_put(&target->object);
	if(!process_begin_exit(observer, 0)
			|| process_finalize_if_quiescent(observer) != 0)
		panic("test: observer finalization failed");
	kobject_put(&observer->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 2);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t tests[] = {
	{ "fault_dead_reclaim", test_fault_dead_reclaim, 1 },
	{ "inert_terminate", test_inert_process_terminate, 1 },
	{ "dead_inspect", test_dead_process_inspect_and_operation_gate, 1 },
};

const integration_test_suite_t integration_test_process_suite = {
	.name = "process",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
