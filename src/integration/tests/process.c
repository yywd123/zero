#include <integration/framework.h>
#include <integration/platform.h>

#include <kernel/address_space_mapping.h>
#include <kernel/capability.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <mm/buddy.h>
#include <kernel/panic.h>

incbin_extern(ring3_process_wait);
incbin_extern(ring3_spin);

static int64_t test_process_wait(void) {
	return integration_test_platform_run_guest(&__ring3_process_wait,
		incbin_sizeof(ring3_process_wait), 0);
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
	{ "process_wait", test_process_wait, 1 },
	{ "inert_terminate", test_inert_process_terminate, 1 },
	{ "dead_inspect", test_dead_process_inspect_and_operation_gate, 1 },
};

const integration_test_suite_t integration_test_process_suite = {
	.name = "process",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
