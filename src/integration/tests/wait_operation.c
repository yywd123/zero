#include <integration/framework.h>
#include <integration/hooks.h>
#include <integration/platform.h>

#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/integration_test.h>
#include <kernel/log.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>
#include <kernel/wait_token.h>
#include <mm/buddy.h>
#include <kernel/panic.h>

incbin_extern(ring3_wait_hook);
incbin_extern(ring3_process_wait_block);

typedef enum {
	WAIT_HOOK_NONE,
	WAIT_HOOK_REGISTRATION_EARLY_WAKE,
	WAIT_HOOK_TOKEN_CANCEL,
	WAIT_HOOK_TOKEN_TERMINATE,
} wait_hook_action_t;

enum {
	FORMAL_WAIT_CALLBACK_NONE,
	FORMAL_WAIT_CALLBACK_SOURCE,
	FORMAL_WAIT_CALLBACK_DEPENDENCY,
};

static volatile uint32_t g_wait_hook_action;
static ranked_spinlock_t g_registration_wait_lock =
	RANKED_SPINLOCK_INITIALIZER(LOCK_RANK_WAIT_QUEUE,
		"test_registration_wait");
static wait_token_object_t *volatile g_registration_wait_token;
static thread_t *volatile g_formal_wait_callback_thread;
static volatile uint32_t g_formal_wait_callback_kind;
static volatile uint32_t g_formal_wait_callback_fired;

typedef struct integration_wait_operation {
	wait_operation_t operation;
	wait_operation_participant_t token_participant;
	wait_token_object_t *token;
} integration_wait_operation_t;

static void integration_wait_token_detach(
		wait_operation_participant_t *participant) {
	integration_wait_operation_t *wait = container_of(participant,
		integration_wait_operation_t, token_participant);
	if(wait_token_unlink_operation(&wait->token->token, &wait->operation))
		(void)wait_operation_participant_settle(participant);
}

static void integration_wait_release(wait_operation_t *operation) {
	integration_wait_operation_t *wait = container_of(operation,
		integration_wait_operation_t, operation);
	if(wait->token) wait_token_object_put(wait->token);
}

static int integration_wait_create(wait_token_object_t *token,
		integration_wait_operation_t **out_wait) {
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(
		per_cpu->current_thread->process->resource_account,
		sizeof(integration_wait_operation_t), integration_wait_release, &base);
	if(ret != 0) return ret;
	integration_wait_operation_t *wait = container_of(base,
		integration_wait_operation_t, operation);
	if(token && !kobject_try_get(&token->object)) {
		wait_operation_put(base);
		return -EOBJCLOSED;
	}
	wait->token = token;
	ret = sched_wait_operation_install_current(base);
	if(ret != 0) goto fail;
	if(token) {
		ret = wait_operation_participant_attach(base, &wait->token_participant,
			integration_wait_token_detach);
		if(ret != 0) goto abandon;
		ret = wait_token_link_operation(&token->token, base);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->token_participant);
			goto abandon;
		}
	}
	*out_wait = wait;
	return 0;

abandon:
	(void)sched_wait_operation_abandon(base);
fail:
	wait_operation_put(base);
	return ret;
}

bool integration_test_wait_yield_override(int64_t *result) {
	wait_hook_action_t action = atomic_load(&g_wait_hook_action,
		ATOMIC_ACQUIRE);
	if(action == WAIT_HOOK_NONE) return false;

	if(action == WAIT_HOOK_REGISTRATION_EARLY_WAKE) {
		integration_wait_operation_t *wait = NULL;
		int ret = integration_wait_create(NULL, &wait);
		if(ret != 0) {
			*result = ret;
			return true;
		}
		irq_flags_t irq_flags = ranked_spinlock_acquire(
			&g_registration_wait_lock);
		if(!wait_operation_complete(&wait->operation, WAIT_RESULT_CONDITION, 0)
				|| !sched_wait_operation_wake(&wait->operation)
				|| !sched_wait_operation_wake(&wait->operation))
			panic("test: registration early wake protocol failed");
		ranked_spinlock_release(&g_registration_wait_lock, irq_flags);
		if(sched_wait_operation_block_current(&wait->operation)) sched_yield();
		*result = sched_wait_operation_finish_current(&wait->operation, NULL);
		sched_wait_operation_frame_complete(&wait->operation);
		return true;
	}
	if(action == WAIT_HOOK_TOKEN_CANCEL || action == WAIT_HOOK_TOKEN_TERMINATE) {
		wait_token_object_t *token = NULL;
		int ret = wait_token_object_create(&token);
		if(ret == 0) ret = wait_token_object_bind(token);
		integration_wait_operation_t *wait = NULL;
		if(ret == 0) ret = integration_wait_create(token, &wait);
		if(ret != 0) {
			if(token) wait_token_object_put(token);
			*result = ret;
			return true;
		}
		if(action == WAIT_HOOK_TOKEN_CANCEL && !kobject_try_get(&token->object))
			panic("test: failed to retain cancellation token");
		atomic_store(&g_registration_wait_token, token, ATOMIC_RELEASE);
		irq_flags_t irq_flags = ranked_spinlock_acquire(
			&g_registration_wait_lock);
		bool pending = wait_operation_result(&wait->operation, NULL)
			== WAIT_RESULT_NONE;
		ranked_spinlock_release(&g_registration_wait_lock, irq_flags);
		if(pending && sched_wait_operation_block_current(&wait->operation))
			sched_yield();
		*result = sched_wait_operation_finish_current(&wait->operation, NULL);
		sched_wait_operation_frame_complete(&wait->operation);
		wait_token_object_put(token);
		return true;
	}
	*result = -EINVAL;
	return true;
}

static void wait_until_thread_blocked(thread_t *thread) {
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(thread) != THREAD_BLOCKED
			&& clocksource_ns() < deadline)
		asm volatile("hlt");
	if(thread_state_load(thread) != THREAD_BLOCKED)
		panic("test: wait hook thread did not block state=%u",
			thread_state_load(thread));
	atomic_store(&g_wait_hook_action, WAIT_HOOK_NONE, ATOMIC_RELEASE);
}

static int64_t test_process_wait_callback_termination(bool dependency) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *target;
	if(process_create(&target) != 0)
		panic("test: formal wait target create failed");
	process_t *caller;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_process_wait_block, incbin_sizeof(ring3_process_wait_block),
		&caller);
	cap_handle_t handle;
	uint64_t rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT
		| CAP_RIGHT_CLOSE;
	uint32_t flags = 0;
	if(dependency) {
		rights |= CAP_RIGHT_REVOKE;
		flags |= CAP_ENTRY_REVOCABLE;
	}
	if(capability_install(&caller->capabilities, &target->object, rights, flags,
			&handle) != 0)
		panic("test: formal wait capability install failed");
	thread->saved_context->regs.rdi = handle;
	atomic_store(&g_formal_wait_callback_thread, thread, ATOMIC_RELEASE);
	atomic_store(&g_formal_wait_callback_kind, dependency
		? FORMAL_WAIT_CALLBACK_DEPENDENCY : FORMAL_WAIT_CALLBACK_SOURCE,
		ATOMIC_RELEASE);
	atomic_store(&g_formal_wait_callback_fired, 0, ATOMIC_RELAXED);
	if(thread_start(thread) != 0)
		panic("test: formal wait caller start failed");
	wait_until_thread_blocked(thread);

	if(dependency) {
		if(capability_revoke(&caller->capabilities, handle) != 0)
			panic("test: formal wait capability revoke failed");
	} else if(!process_begin_exit(target, 17)
			|| process_finalize_if_quiescent(target) != 0) {
		panic("test: formal wait target finalization failed");
	}
	if(atomic_load(&g_formal_wait_callback_fired, ATOMIC_ACQUIRE) != 1)
		panic("test: formal wait callback termination hook did not fire");
	integration_test_phase4_fault_hit(dependency ? PHASE4_FAULT_WAIT_REVOKE
		: PHASE4_FAULT_WAIT_TARGET_DEATH);
	atomic_store(&g_formal_wait_callback_kind, FORMAL_WAIT_CALLBACK_NONE,
		ATOMIC_RELEASE);
	atomic_store(&g_formal_wait_callback_thread, NULL, ATOMIC_RELEASE);
	(void)capability_close(&caller->capabilities, handle);

	int64_t status = integration_test_platform_wait_process_death(caller);
	if(dependency && (!process_begin_exit(target, 0)
			|| process_finalize_if_quiescent(target) != 0))
		panic("test: revoked formal wait target cleanup failed");
	kobject_put(&thread->object);
	kobject_put(&caller->object);
	kobject_put(&target->object);
	if(status != 0) return -EINVAL;
	return integration_test_platform_drain_reclaim_quiescent(baseline)
		? 0 : -ENOMEM;
}

static int64_t test_registration_wake_before_switch(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process_full(
		&__ring3_wait_hook, incbin_sizeof(ring3_wait_hook), &process,
		false, NULL, false);
	atomic_store(&g_wait_hook_action, WAIT_HOOK_REGISTRATION_EARLY_WAKE,
		ATOMIC_RELEASE);
	if(thread_start(thread) != 0) panic("test: early-wake thread start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(process);
	atomic_store(&g_wait_hook_action, WAIT_HOOK_NONE, ATOMIC_RELEASE);
	/* guest将hook的真实等待结果作为exit status，不能以普通yield的0替代。 */
	bool early_valid = status == WAIT_RESULT_CONDITION
		&& process->exit_record.reason == ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
		&& process->exit_record.status == WAIT_RESULT_CONDITION
		&& process->exit_record.fault_vector == 0
		&& process->exit_record.fault_address == 0;
	bool dead_valid = process_state_load(process) == PROCESS_DEAD
		&& address_space_state_load(&process->address_space) == ADDRESS_SPACE_DEAD
		&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0
		&& atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) == 0
		&& !process->address_space.pgd && !process->resource_account
		&& list_empty(&process->address_space.mappings);
	printk("test: early-wake early=%u dead=%u status=%ld\n",
		early_valid, dead_valid, status);
	kobject_put(&process->object);
	/* 页数相等不单证terminal/association-put/retire队列已清空。 */
	if(!integration_test_platform_drain_reclaim_quiescent(baseline)) return -ENOMEM;
	if(!early_valid || !dead_valid) return -EINVAL;
	printk("test: early-wake DEAD/page-baseline PASS pending=%lu\n",
		wait_operation_pending());
	return 0;
}

static int64_t test_registration_token_cancel(void) {
	atomic_store(&g_registration_wait_token, NULL, ATOMIC_RELEASE);
	atomic_store(&g_wait_hook_action, WAIT_HOOK_TOKEN_CANCEL, ATOMIC_RELEASE);
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_wait_hook, incbin_sizeof(ring3_wait_hook), &process);
	if(thread_start(thread) != 0)
		panic("test: token waiter thread_start failed");
	wait_until_thread_blocked(thread);
	wait_token_object_t *token = atomic_load(&g_registration_wait_token,
		ATOMIC_ACQUIRE);
	if(!token || wait_token_object_cancel(token) != 0)
		panic("test: token waiter cancel failed");
	wait_token_object_put(token);
	atomic_store(&g_registration_wait_token, NULL, ATOMIC_RELEASE);
	int64_t status = integration_test_platform_wait_process_death(process);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	return status == WAIT_RESULT_CANCELED ? 0 : -EINVAL;
}

static int64_t test_registration_token_terminate(void) {
	atomic_store(&g_registration_wait_token, NULL, ATOMIC_RELEASE);
	atomic_store(&g_wait_hook_action, WAIT_HOOK_TOKEN_TERMINATE, ATOMIC_RELEASE);
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_wait_hook, incbin_sizeof(ring3_wait_hook), &process);
	if(thread_start(thread) != 0)
		panic("test: token termination thread_start failed");
	wait_until_thread_blocked(thread);
	wait_token_object_t *token = atomic_load(&g_registration_wait_token,
		ATOMIC_ACQUIRE);
	if(!token || thread_terminate(thread) != 0)
		panic("test: token waiter terminate failed");
	int64_t status = integration_test_platform_wait_process_death(process);
	if(wait_token_object_cancel(token) != 0)
		panic("test: detached token cancel failed");
	wait_token_object_put(token);
	atomic_store(&g_registration_wait_token, NULL, ATOMIC_RELEASE);
	kobject_put(&thread->object);
	kobject_put(&process->object);
	return status == 0 ? 0 : -EINVAL;
}

static int64_t test_process_wait_dead_terminate(void) {
	return test_process_wait_callback_termination(false);
}

static int64_t test_process_wait_revoke_terminate(void) {
	return test_process_wait_callback_termination(true);
}

static int64_t test_wait_early_wake(void) {
	return test_registration_wake_before_switch();
}

static int64_t test_wait_token_cancel(void) {
	return test_registration_token_cancel();
}

static int64_t test_wait_token_terminate(void) {
	return test_registration_token_terminate();
}

void integration_test_wait_formal_callback(bool dependency) {
	uint32_t expected = dependency ? FORMAL_WAIT_CALLBACK_DEPENDENCY
		: FORMAL_WAIT_CALLBACK_SOURCE;
	if(atomic_load(&g_formal_wait_callback_kind, ATOMIC_ACQUIRE) != expected)
		return;
	if(atomic_fetch_add(&g_formal_wait_callback_fired, 1, ATOMIC_ACQ_REL) != 0)
		panic("test: formal wait callback hook fired more than once");
	thread_t *thread = atomic_load(&g_formal_wait_callback_thread,
		ATOMIC_ACQUIRE);
	if(!thread || thread_terminate(thread) != 0)
		panic("test: formal wait callback could not terminate caller");
}

static const integration_test_case_t tests[] = {
	{ "process_wait_dead_terminate", test_process_wait_dead_terminate, 1 },
	{ "process_wait_revoke_terminate", test_process_wait_revoke_terminate, 1 },
	{ "wait_early_wake", test_wait_early_wake, 1 },
	{ "wait_token_cancel", test_wait_token_cancel, 1 },
	{ "wait_token_terminate", test_wait_token_terminate, 1 },
};

const integration_test_suite_t integration_test_wait_operation_suite = {
	.name = "wait_operation",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
