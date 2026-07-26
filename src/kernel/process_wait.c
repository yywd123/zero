#include <kernel/process_wait.h>

#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/sched.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/user_copy.h>
#include <kernel/wait_token_capability.h>

#include <utils/atomic.h>
#include <utils/debug.h>
#include <utils/memutils.h>

typedef struct process_syscall_wait {
	process_waiter_t source;
	deadline_node_t deadline;
	capability_dependency_t dependency;
	resource_account_t *account;
	thread_t *thread;
	process_t **target_owner;
	capability_authority_ref_t *authority_owner;
	wait_token_object_t **token_owner;
	uint64_t generation;
	volatile int32_t dependency_error;
	volatile uint32_t pending_result;
	bool waiter_charged;
	bool deadline_charged;
} process_syscall_wait_t;

static int process_syscall_wait_charge(process_syscall_wait_t *wait,
		uint64_t deadline_ns) {
	int ret = resource_account_charge(wait->account, PROCESS_RESOURCE_WAITER, 1);
	if(ret != 0) return ret;
	wait->waiter_charged = true;
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(wait->account, PROCESS_RESOURCE_DEADLINE, 1);
		if(ret != 0) return ret;
		wait->deadline_charged = true;
	}
	return 0;
}

static void process_syscall_wait_debit(process_syscall_wait_t *wait) {
	if(wait->deadline_charged) {
		if(resource_account_debit(wait->account, PROCESS_RESOURCE_DEADLINE, 1)
				!= 0)
			panic("process wait: deadline charge mismatch");
		wait->deadline_charged = false;
	}
	if(wait->waiter_charged) {
		if(resource_account_debit(wait->account, PROCESS_RESOURCE_WAITER, 1)
				!= 0)
			panic("process wait: waiter charge mismatch");
		wait->waiter_charged = false;
	}
}

static void process_syscall_wait_wake(void *context, wait_result_t result) {
	process_syscall_wait_t *wait = context;
	uint32_t none = WAIT_RESULT_NONE;
	(void)atomic_compare_exchange_strong(&wait->pending_result, &none, result,
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE);
	if(sched_wait_win(wait->thread, wait->generation, result))
		(void)sched_wait_wake(wait->thread, wait->generation);
}

static void process_syscall_dependency_wake(void *context, int error) {
	process_syscall_wait_t *wait = context;
	atomic_store(&wait->dependency_error, error, ATOMIC_RELEASE);
	process_syscall_wait_wake(wait, WAIT_RESULT_REVOKED);
}

static void process_syscall_deadline_expire(void *context,
		uint64_t generation) {
	process_syscall_wait_t *wait = context;
	if(wait->generation == generation)
		process_syscall_wait_wake(wait, WAIT_RESULT_TIMEOUT);
}

static void process_syscall_wait_cleanup(void *context, uint64_t generation) {
	process_syscall_wait_t *wait = context;
	process_waiter_detach(&wait->source);
	(void)deadline_detach(&wait->deadline, generation);
	capability_dependency_detach(&wait->dependency);
	process_syscall_wait_debit(wait);
	if(thread_state_load(wait->thread) != THREAD_EXITED) return;
	if(wait->token_owner && *wait->token_owner) {
		wait_token_object_put(*wait->token_owner);
		*wait->token_owner = NULL;
	}
	capability_authority_ref_release(wait->authority_owner);
	if(wait->target_owner && *wait->target_owner) {
		kobject_put(&(*wait->target_owner)->object);
		*wait->target_owner = NULL;
	}
}

static int process_syscall_wait_result(process_syscall_wait_t *wait,
		wait_result_t result) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_CANCELED: return -ECANCELED;
		case WAIT_RESULT_REVOKED: {
			int error = atomic_load(&wait->dependency_error, ATOMIC_ACQUIRE);
			return error ? error : -EKEYREVOKED;
		}
		case WAIT_RESULT_THREAD_DEATH: return -ECANCELED;
		default: return -ECANCELED;
	}
}

static int process_syscall_wait_once(process_t *target, process_t *caller,
		cap_handle_t handle, const capability_authority_ref_t *authority,
		uint64_t deadline_ns, wait_token_object_t *token,
		process_t **target_owner, capability_authority_ref_t *authority_owner,
		wait_token_object_t **token_owner) {
	process_syscall_wait_t wait = {
		.account = caller->resource_account,
		.thread = per_cpu->current_thread,
		.target_owner = target_owner,
		.authority_owner = authority_owner,
		.token_owner = token_owner,
	};
	process_waiter_init(&wait.source);
	deadline_node_init(&wait.deadline);
	capability_dependency_init(&wait.dependency);
	int ret = sched_wait_prepare_current(&wait.generation);
	if(ret != 0) return ret;
	ret = process_syscall_wait_charge(&wait, deadline_ns);
	if(ret != 0) goto abort_local;
	uint32_t cleanup = WAIT_CLEANUP_SOURCE | WAIT_CLEANUP_DEPENDENCY;
	if(deadline_ns != UINT64_MAX) cleanup |= WAIT_CLEANUP_DEADLINE;
	ret = sched_wait_set_cleanup_current(wait.generation, cleanup,
		process_syscall_wait_cleanup, &wait);
	if(ret != 0) goto abort_local;
	if(token) {
		ret = sched_wait_link_token_current(wait.generation, token);
		if(ret != 0) goto abort;
	}
	ret = capability_dependency_attach(&caller->capabilities, handle, authority,
		process_syscall_dependency_wake, &wait, &wait.dependency);
	if(ret != 0) goto abort;
	ret = process_waiter_attach(target, &wait.source,
		process_syscall_wait_wake, &wait);
	if(ret != 0) goto abort;
	if(deadline_ns != UINT64_MAX) {
		ret = deadline_attach(&wait.deadline, deadline_ns, wait.generation,
			process_syscall_deadline_expire, &wait);
		if(ret != 0) goto abort;
	}
	if(!sched_wait_arm_and_block_locked(wait.generation)) {
		ret = -ECANCELED;
		goto abort;
	}
	wait_result_t pending = atomic_load(&wait.pending_result, ATOMIC_ACQUIRE);
	if(pending != WAIT_RESULT_NONE
			&& sched_wait_win(wait.thread, wait.generation, pending))
		(void)sched_wait_wake(wait.thread, wait.generation);
	sched_yield();
	return process_syscall_wait_result(&wait,
		sched_wait_finish_current(wait.generation));

abort:
	if(!sched_wait_abort_current(wait.generation))
		return process_syscall_wait_result(&wait,
			sched_wait_finish_current(wait.generation));
	return ret == 1 ? 0 : ret;

abort_local:
	process_syscall_wait_cleanup(&wait, wait.generation);
	if(!sched_wait_abort_current(wait.generation))
		panic("process wait: unpublished wait abort lost ownership");
	return ret;
}

static void process_syscall_finish_token(wait_token_object_t *token, int ret) {
	if(!token) return;
	wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
		: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
		: ret == -ECANCELED ? WAIT_RESULT_CANCELED
		: (ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
			? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED;
	(void)wait_token_object_finish(token, result);
}

int process_wait_syscall(process_t *caller, cap_handle_t process_handle,
		uintptr_t user_descriptor) {
	syscall_process_wait_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_PROCESS_WAIT_DESCRIPTOR_V1_SIZE, SYSCALL_PROCESS_WAIT_NONBLOCK);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0) return -EINVAL;
	bool nonblocking = descriptor.flags & SYSCALL_PROCESS_WAIT_NONBLOCK;
	if(nonblocking && (descriptor.deadline_ns != 0 || descriptor.wait_token != 0))
		return -EINVAL;

	process_t *target = NULL;
	ret = process_capability_lookup_inspect(caller, process_handle,
		CAP_RIGHT_PROCESS_WAIT, &target);
	capability_authority_ref_t authority = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(&caller->capabilities,
		process_handle, &authority);
	wait_token_object_t *token = NULL;
	while(ret == 0) {
		if(process_state_load(target) == PROCESS_DEAD) break;
		if(nonblocking) {
			ret = -EAGAIN;
			break;
		}
		if(descriptor.deadline_ns != UINT64_MAX
				&& clocksource_ns() >= descriptor.deadline_ns) {
			ret = -ETIMEDOUT;
			break;
		}
		if(!token && descriptor.wait_token != 0) {
			ret = wait_token_capability_bind(caller, descriptor.wait_token, &token);
			if(ret != 0) break;
		}
		ret = process_syscall_wait_once(target, caller, process_handle, &authority,
			descriptor.deadline_ns, token, &target, &authority, &token);
		if(ret != 0) break;
	}
	if(ret == 0) ret = capability_authority_validate_frozen(
		&caller->capabilities, process_handle, &authority);
	if(ret == 0) ret = process_exit_record_read(target, &descriptor.exit_record);
	if(ret == 0) {
		uintptr_t output = user_descriptor
			+ offsetof(syscall_process_wait_descriptor_t, exit_record);
		address_space_user_range_reservation_t reservation = {0};
		ret = address_space_user_range_stabilize(&caller->address_space, output,
			SYSCALL_PROCESS_EXIT_RECORD_V1_SIZE, USER_ACCESS_WRITE, &reservation);
		if(ret == 0) ret = copy_to_user((void *)output, &descriptor.exit_record,
			SYSCALL_PROCESS_EXIT_RECORD_V1_SIZE);
		address_space_user_range_release(&reservation);
	}
	if(!nonblocking) process_syscall_finish_token(token, ret);
	if(token) wait_token_object_put(token);
	capability_authority_ref_release(&authority);
	if(target) kobject_put(&target->object);
	return ret;
}
