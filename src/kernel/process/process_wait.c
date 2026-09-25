#include <kernel/process_wait.h>

#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/sched.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/user_copy.h>
#include <kernel/wait_operation.h>
#include <kernel/wait_token_capability.h>

#include <utils/atomic.h>
#include <kernel/panic.h>

typedef struct process_wait_operation {
	wait_operation_t operation;
	process_waiter_t source;
	deadline_node_t deadline;
	capability_dependency_t dependency;
	wait_operation_participant_t source_participant;
	wait_operation_participant_t deadline_participant;
	wait_operation_participant_t dependency_participant;
	wait_operation_participant_t token_participant;
	process_t *target;
	capability_authority_ref_t authority;
	wait_token_object_t *token;
	uint64_t deadline_generation;
	bool deadline_charged;
	bool owns_context_refs;
} process_wait_operation_t;

static process_wait_operation_t *process_wait_from_participant(
		wait_operation_participant_t *participant, size_t offset) {
	return (process_wait_operation_t *)((uintptr_t)participant - offset);
}

static void process_wait_source_detach(
		wait_operation_participant_t *participant) {
	process_wait_operation_t *wait = process_wait_from_participant(participant,
		offsetof(process_wait_operation_t, source_participant));
	if(process_waiter_try_detach_operation(&wait->source))
		(void)wait_operation_participant_settle(participant);
}

static void process_wait_deadline_detach(
		wait_operation_participant_t *participant) {
	process_wait_operation_t *wait = process_wait_from_participant(participant,
		offsetof(process_wait_operation_t, deadline_participant));
	if(deadline_try_detach(&wait->deadline, wait->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void process_wait_dependency_detach(
		wait_operation_participant_t *participant) {
	process_wait_operation_t *wait = process_wait_from_participant(participant,
		offsetof(process_wait_operation_t, dependency_participant));
	if(capability_dependency_try_detach(&wait->dependency))
		(void)wait_operation_participant_settle(participant);
}

static void process_wait_token_detach(
		wait_operation_participant_t *participant) {
	process_wait_operation_t *wait = process_wait_from_participant(participant,
		offsetof(process_wait_operation_t, token_participant));
	if(wait_token_unlink_operation(&wait->token->token, &wait->operation))
		(void)wait_operation_participant_settle(participant);
}

static void process_wait_operation_release(wait_operation_t *operation) {
	process_wait_operation_t *wait = container_of(operation,
		process_wait_operation_t, operation);
	if(wait->deadline_charged) {
		if(resource_account_debit(operation->account, RESOURCE_DEADLINES, 1) != 0)
			panic("process wait: deadline charge mismatch");
		wait->deadline_charged = false;
	}
	/*
	 * Context references are owned by the operation only while the waiting
	 * syscall frame is blocked. Normal return transfers them back before the
	 * creator put; callback/thread-death termination never returns, so release
	 * must drop them here.
	 */
	if(wait->owns_context_refs) {
		if(wait->token) wait_token_object_put(wait->token);
		capability_authority_ref_release(&wait->authority);
		if(wait->target) kobject_put(&wait->target->object);
	}
}

static void process_wait_dependency_wake(void *context, int error) {
	wait_operation_t *operation = context;
	if(wait_operation_complete(operation, WAIT_RESULT_REVOKED, error))
		(void)sched_wait_operation_wake(operation);
}

static void process_wait_deadline_expire(void *context, uint64_t generation) {
	process_wait_operation_t *wait = context;
	if(wait->deadline_generation == generation
			&& wait_operation_complete(&wait->operation, WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(&wait->operation);
}

static int process_wait_operation_create(process_t *target, process_t *caller,
		cap_handle_t handle, const capability_authority_ref_t *authority,
		uint64_t deadline_ns, wait_token_object_t *token,
		process_wait_operation_t **out_wait) {
	*out_wait = NULL;
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(caller->resource_account,
		sizeof(process_wait_operation_t), process_wait_operation_release, &base);
	if(ret != 0) return ret;
	process_wait_operation_t *wait = container_of(base,
		process_wait_operation_t, operation);
	process_waiter_init(&wait->source);
	deadline_node_init(&wait->deadline);
	capability_dependency_init(&wait->dependency);
	/* Borrowed during construction; ownership transfers only on success. */
	wait->target = target;
	wait->authority = *authority;
	wait->token = token;
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(caller->resource_account,
			RESOURCE_DEADLINES, 1);
		if(ret != 0) goto fail;
		wait->deadline_charged = true;
	}
	ret = sched_wait_operation_install_current(&wait->operation);
	if(ret != 0) goto fail;
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->dependency_participant, process_wait_dependency_detach);
	if(ret != 0) goto abandon;
	ret = capability_dependency_attach(&caller->capabilities, handle, authority,
		process_wait_dependency_wake, &wait->operation, &wait->dependency);
	if(ret != 0) {
		(void)wait_operation_participant_settle(&wait->dependency_participant);
		goto abandon;
	}
	ret = process_waiter_attach_operation(target, &wait->source,
		&wait->operation, &wait->source_participant, process_wait_source_detach);
	if(ret != 0) goto abandon;
	if(deadline_ns != UINT64_MAX) {
		wait->deadline_generation = 1;
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->deadline_participant, process_wait_deadline_detach);
		if(ret != 0) goto abandon;
		ret = deadline_attach(&wait->deadline, deadline_ns,
			wait->deadline_generation, process_wait_deadline_expire, wait);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->deadline_participant);
			goto abandon;
		}
	}
	if(token) {
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->token_participant, process_wait_token_detach);
		if(ret != 0) goto abandon;
		ret = wait_token_link_operation(&token->token, &wait->operation);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->token_participant);
			goto abandon;
		}
	}
	/*
	 * Ownership of the caller-held target, authority and token references
	 * transfers into the operation only after every participant is attached.
	 * Failure before this point leaves ownership with the caller.
	 */
	wait->owns_context_refs = true;
	*out_wait = wait;
	return 0;

abandon:
	(void)sched_wait_operation_abandon(&wait->operation);
fail:
	wait_operation_put(&wait->operation);
	return ret == 1 ? 0 : ret;
}

static int process_wait_result(wait_result_t result, int32_t detail) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_CANCELED:
		case WAIT_RESULT_THREAD_DEATH: return -ECANCELED;
		case WAIT_RESULT_REVOKED: return detail ? detail : -EKEYREVOKED;
		default: return -ECANCELED;
	}
}

static void process_wait_drain_participants(process_wait_operation_t *wait) {
	wait_operation_participant_t *participants[] = {
		&wait->dependency_participant,
		&wait->source_participant,
		&wait->deadline_participant,
		&wait->token_participant,
	};
	for(size_t i = 0; i < sizeof(participants) / sizeof(participants[0]);
			i++) {
		wait_operation_participant_t *participant = participants[i];
		if(atomic_load(&participant->attached, ATOMIC_ACQUIRE) != 0
				&& participant->detach)
			participant->detach(participant);
	}
}

static int process_wait_once(process_t *caller, cap_handle_t handle,
		uint64_t deadline_ns, process_t **target_owner,
		capability_authority_ref_t *authority_owner,
		wait_token_object_t **token_owner) {
	process_t *target = *target_owner;
	const capability_authority_ref_t authority = *authority_owner;
	wait_token_object_t *token = *token_owner;
	process_wait_operation_t *wait = NULL;
	int ret = process_wait_operation_create(target, caller, handle, &authority,
		deadline_ns, token, &wait);
	if(ret != 0 || !wait) return ret;
	/* The operation now owns the original frame references. */
	*target_owner = NULL;
	*authority_owner = (capability_authority_ref_t){0};
	*token_owner = NULL;
	if(sched_wait_operation_block_current(&wait->operation)) sched_yield();
	int32_t detail = 0;
	wait_result_t result = sched_wait_operation_finish_current(&wait->operation,
		&detail);
	/*
	 * Settle participants from syscall context before moving ownership back.
	 * Detaches that lose to an in-flight callback leave the participant for
	 * the deferred reaper and keep the matching reference in the operation.
	 */
	process_wait_drain_participants(wait);
	if(wait->target) {
		*target_owner = wait->target;
		wait->target = NULL;
	}
	if(wait->authority.object) {
		*authority_owner = wait->authority;
		wait->authority = (capability_authority_ref_t){0};
	}
	if(wait->token && atomic_load(&wait->token_participant.attached,
			ATOMIC_ACQUIRE) == 0) {
		*token_owner = wait->token;
		wait->token = NULL;
	}
	wait->owns_context_refs = wait->target || wait->authority.object
		|| wait->token;
	ret = process_wait_result(result, detail);
	sched_wait_operation_frame_complete(&wait->operation);
	return ret;
}

static void process_wait_finish_token(wait_token_object_t *token, int ret) {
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
	zero_experimental_wait_process_wait_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
		ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0) return -EINVAL;
	bool nonblocking = descriptor.flags
		& ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK;
	if(nonblocking && (descriptor.deadline_ns != 0 || descriptor.wait_token != 0))
		return -EINVAL;

	process_t *target = NULL;
	ret = process_capability_lookup_inspect(caller, process_handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT, &target);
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
		ret = process_wait_once(caller, process_handle, descriptor.deadline_ns,
			&target, &authority, &token);
		if(ret != 0) break;
	}
	if(ret == 0) ret = capability_authority_validate_frozen(
		&caller->capabilities, process_handle, &authority);
	if(ret == 0) ret = process_exit_record_read(target, &descriptor.exit_record);
	if(ret == 0) {
		uintptr_t output = user_descriptor
			+ offsetof(zero_experimental_wait_process_wait_descriptor_t,
				exit_record);
		address_space_user_range_reservation_t reservation = {0};
		ret = address_space_user_range_stabilize(&caller->address_space, output,
			ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_SIZE, USER_ACCESS_WRITE,
			&reservation);
		if(ret == 0) ret = copy_to_user((void *)output, &descriptor.exit_record,
			ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_SIZE);
		address_space_user_range_release(&reservation);
	}
	if(!nonblocking) process_wait_finish_token(token, ret);
	if(token) wait_token_object_put(token);
	capability_authority_ref_release(&authority);
	if(target) kobject_put(&target->object);
	return ret;
}
