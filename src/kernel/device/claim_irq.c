#include <kernel/device_claim_authority.h>
#include <kernel/device_irq_route.h>

#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/sched.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/user_copy.h>
#include <kernel/wait_operation.h>
#include <kernel/wait_token_capability.h>

#include <utils/atomic.h>
#include <utils/debug.h>

extern struct intr_regs_frame *claim_irq_dispatch(struct intr_regs_frame *frame,
	void *data);

enum {
	CLAIM_IRQ_MASKED,
	CLAIM_IRQ_UNMASKED,
	CLAIM_IRQ_PENDING,
	CLAIM_IRQ_REVOKING,
	CLAIM_IRQ_ARMING,
	CLAIM_IRQ_MASKING,
	CLAIM_IRQ_ACKING,
};

static irq_flags_t irq_lock(device_claim_irq_resource_object_t *resource) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&resource->lock);
	return 0;
#else
	return irq_spinlock_acquire(&resource->lock);
#endif
}

static void irq_unlock(device_claim_irq_resource_object_t *resource,
		irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&resource->lock);
#else
	irq_spinlock_release(&resource->lock, flags);
#endif
}

static int lookup(process_t *process, cap_handle_t handle, uint64_t right,
		device_claim_irq_resource_object_t **out_resource) {
	*out_resource = NULL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_DEVICE_CLAIM_IRQ_RESOURCE, right, &base);
	if(ret == 0) {
		device_claim_irq_resource_object_t *resource = container_of(base,
			device_claim_irq_resource_object_t, object);
		if(resource->claim->owner_identity != process->address_space.identity
				|| atomic_load(&resource->claim->state, ATOMIC_ACQUIRE)
					!= DEVICE_CLAIM_AUTHORITY_ACTIVE) {
			kobject_put(base);
			return -EKEYREVOKED;
		}
		*out_resource = resource;
	}
	return ret;
}

static int irq_operation_begin(device_claim_authority_t *claim) {
	raw_spinlock_acquire(&claim->operation_lock);
	int ret = atomic_load(&claim->state, ATOMIC_ACQUIRE)
		== DEVICE_CLAIM_AUTHORITY_ACTIVE ? 0 : -EKEYREVOKED;
	if(ret == 0 && claim->active_operations == UINT32_MAX) ret = -EOVERFLOW;
	if(ret == 0) claim->active_operations++;
	raw_spinlock_release(&claim->operation_lock);
	return ret;
}

static void irq_operation_end(device_claim_authority_t *claim) {
	raw_spinlock_acquire(&claim->operation_lock);
	if(claim->active_operations == 0)
		panic("device claim IRQ: operation gate underflow");
	claim->active_operations--;
	raw_spinlock_release(&claim->operation_lock);
	if(atomic_load(&claim->state, ATOMIC_ACQUIRE)
			== DEVICE_CLAIM_AUTHORITY_REVOKING)
		(void)device_claim_authority_revoke(claim, 1);
}

int64_t device_claim_irq_arm_syscall(process_t *process, cap_handle_t handle) {
	device_claim_irq_resource_object_t *resource = NULL;
	int ret = lookup(process, handle, ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_ARM,
		&resource);
	bool operation_started = false;
	if(ret == 0) {
		irq_flags_t lock_flags = irq_lock(resource);
		if(resource->outstanding) ret = -EALREADY;
		else if(resource->state != CLAIM_IRQ_MASKED) ret = -EALREADY;
		else resource->state = CLAIM_IRQ_ARMING;
		irq_unlock(resource, lock_flags);
	}
	if(ret == 0) {
		ret = irq_operation_begin(resource->claim);
		operation_started = ret == 0;
		if(ret != 0) {
			irq_flags_t lock_flags = irq_lock(resource);
			if(resource->state == CLAIM_IRQ_ARMING)
				resource->state = CLAIM_IRQ_REVOKING;
			irq_unlock(resource, lock_flags);
		}
	}
	if(ret == 0) {
		ret = device_irq_unmask(resource->vector,
			claim_irq_dispatch, resource);
		irq_flags_t lock_flags = irq_lock(resource);
		bool revoking = atomic_load(&resource->claim->state, ATOMIC_ACQUIRE)
			!= DEVICE_CLAIM_AUTHORITY_ACTIVE;
		if(resource->state == CLAIM_IRQ_ARMING && !revoking)
			resource->state = ret == 0 ? CLAIM_IRQ_UNMASKED : CLAIM_IRQ_MASKED;
		else if(resource->state == CLAIM_IRQ_ARMING && revoking) {
			resource->state = CLAIM_IRQ_REVOKING;
			if(ret == 0) ret = -EKEYREVOKED;
		}
		else if(resource->state == CLAIM_IRQ_PENDING && ret == 0) ret = 0;
		else if(ret == 0) ret = -EKEYREVOKED;
		irq_unlock(resource, lock_flags);
		if(ret == -EKEYREVOKED)
			(void)device_irq_mask(resource->vector,
				claim_irq_dispatch, resource);
	}
	if(operation_started) irq_operation_end(resource->claim);
	if(resource) kobject_put(&resource->object);
	return ret;
}

int64_t device_claim_irq_mask_syscall(process_t *process, cap_handle_t handle) {
	device_claim_irq_resource_object_t *resource = NULL;
	int ret = lookup(process, handle,
		ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK_OPERATION, &resource);
	bool mask = false;
	if(ret == 0) {
		irq_flags_t lock_flags = irq_lock(resource);
		if(resource->state == CLAIM_IRQ_UNMASKED) {
			resource->state = CLAIM_IRQ_MASKING;
			mask = true;
		} else if(resource->state == CLAIM_IRQ_REVOKING) ret = -EKEYREVOKED;
		irq_unlock(resource, lock_flags);
	}
	if(ret == 0 && mask) ret = device_irq_mask(resource->vector,
		claim_irq_dispatch, resource);
	if(mask) {
		irq_flags_t lock_flags = irq_lock(resource);
		if(resource->state == CLAIM_IRQ_MASKING)
			resource->state = ret == 0 ? CLAIM_IRQ_MASKED : CLAIM_IRQ_UNMASKED;
		else if(ret == 0) ret = -EKEYREVOKED;
		irq_unlock(resource, lock_flags);
	}
	if(resource) kobject_put(&resource->object);
	return ret;
}

int64_t device_claim_irq_delivery_read_syscall(process_t *process,
		cap_handle_t handle, uintptr_t user_buffer, uint64_t capacity,
		uint64_t flags) {
	if(capacity > UINT32_MAX || flags != 0) return flags ? -EINVAL : -ERANGE;
	device_claim_irq_resource_object_t *resource = NULL;
	int ret = lookup(process, handle,
		ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_READ_DELIVERY, &resource);
	if(ret != 0) return ret;
	if(capacity == 0) { kobject_put(&resource->object); return 64; }
	if(capacity < 64) { kobject_put(&resource->object); return -EMSGSIZE; }
	zero_experimental_device_irq_delivery_t delivery;
	irq_flags_t lock_flags = irq_lock(resource);
	if(!resource->outstanding) ret = -EAGAIN;
	else delivery = (zero_experimental_device_irq_delivery_t) {
		.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DELIVERY,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(delivery) },
		.delivery_identity = resource->delivery_identity,
		.resource_epoch = resource->resource.resource_epoch,
		.delivery_sequence = resource->delivery_sequence,
		.timestamp_ns = resource->delivery_timestamp_ns,
	};
	irq_unlock(resource, lock_flags);
	kobject_put(&resource->object);
	if(ret == 0) ret = copy_to_user((void *)user_buffer, &delivery,
		sizeof(delivery));
	return ret == 0 ? (int64_t)sizeof(delivery) : ret;
}

int64_t device_claim_irq_ack_syscall(process_t *process, cap_handle_t handle,
		uint64_t identity_low, uint64_t identity_high, uint64_t flags) {
	if(flags == 0 || (flags & ~ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_MASK)
			|| flags == ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_MASK) return -EINVAL;
	device_claim_irq_resource_object_t *resource = NULL;
	int ret = lookup(process, handle, ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_ACK,
		&resource);
	if(ret == 0) {
		irq_flags_t lock_flags = irq_lock(resource);
		if(resource->state == CLAIM_IRQ_REVOKING) ret = -EKEYREVOKED;
		else if(!resource->outstanding) ret = -EAGAIN;
		else if(resource->delivery_identity.low != identity_low
				|| resource->delivery_identity.high != identity_high) ret = -ESTALE;
		else if(flags & ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_REARM)
			resource->state = CLAIM_IRQ_ACKING;
		else {
			resource->outstanding = false;
			resource->state = CLAIM_IRQ_MASKED;
		}
		irq_unlock(resource, lock_flags);
	}
	bool operation_started = false;
	if(ret == 0 && (flags & ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_REARM)) {
		ret = irq_operation_begin(resource->claim);
		operation_started = ret == 0;
		if(ret != 0) {
			irq_flags_t lock_flags = irq_lock(resource);
			if(resource->state == CLAIM_IRQ_ACKING)
				resource->state = CLAIM_IRQ_REVOKING;
			irq_unlock(resource, lock_flags);
		}
	}
	if(ret == 0 && (flags & ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_REARM))
		ret = device_irq_unmask(resource->vector,
			claim_irq_dispatch, resource);
	if(resource && (flags & ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_REARM)) {
		irq_flags_t lock_flags = irq_lock(resource);
		bool revoking = atomic_load(&resource->claim->state, ATOMIC_ACQUIRE)
			!= DEVICE_CLAIM_AUTHORITY_ACTIVE;
		if(resource->state == CLAIM_IRQ_ACKING && !revoking) {
			if(ret == 0) {
				resource->outstanding = false;
				resource->state = CLAIM_IRQ_UNMASKED;
			} else resource->state = CLAIM_IRQ_PENDING;
		} else if(resource->state == CLAIM_IRQ_ACKING && revoking) {
			resource->state = CLAIM_IRQ_REVOKING;
			if(ret == 0) ret = -EKEYREVOKED;
		} else if(resource->state == CLAIM_IRQ_PENDING && ret == 0) ret = 0;
		else if(ret == 0) ret = -EKEYREVOKED;
		irq_unlock(resource, lock_flags);
		if(ret == -EKEYREVOKED)
			(void)device_irq_mask(resource->vector,
				claim_irq_dispatch, resource);
	}
	if(operation_started) irq_operation_end(resource->claim);
	if(resource) kobject_put(&resource->object);
	return ret;
}

typedef struct claim_irq_wait_operation {
	wait_operation_t operation;
	deadline_node_t deadline;
	capability_dependency_t dependency;
	wait_operation_participant_t source_participant;
	wait_operation_participant_t deadline_participant;
	wait_operation_participant_t dependency_participant;
	wait_operation_participant_t token_participant;
	device_claim_irq_resource_object_t *resource;
	capability_authority_ref_t authority;
	wait_token_object_t *token;
	uint64_t deadline_generation;
	volatile uint32_t callback_owned;
	bool source_attached;
	bool deadline_charged;
} claim_irq_wait_operation_t;

static claim_irq_wait_operation_t *claim_irq_wait_from_participant(
		wait_operation_participant_t *participant, size_t offset) {
	return (claim_irq_wait_operation_t *)((uintptr_t)participant - offset);
}

void device_claim_irq_wake_waiter(device_claim_irq_resource_object_t *resource,
		wait_result_t result) {
	wait_operation_t *operation = NULL;
	wait_operation_participant_t *participant = NULL;
	claim_irq_wait_operation_t *wait = NULL;
	irq_flags_t flags = irq_lock(resource);
	operation = resource->wait_operation;
	if(operation) {
		wait = container_of(operation, claim_irq_wait_operation_t, operation);
		resource->wait_operation = NULL;
		wait->source_attached = false;
		if(!wait_operation_get(operation))
			panic("device claim IRQ wait: callback retain failed");
		atomic_store(&wait->callback_owned, 1, ATOMIC_RELEASE);
		participant = &wait->source_participant;
	}
	irq_unlock(resource, flags);
	if(!operation) return;
	(void)wait_operation_complete(operation, result,
		result == WAIT_RESULT_REVOKED ? -EKEYREVOKED : 0);
	(void)sched_wait_operation_wake(operation);
	atomic_store(&wait->callback_owned, 0, ATOMIC_RELEASE);
	(void)wait_operation_participant_settle(participant);
	wait_operation_put(operation);
}

static void claim_irq_dependency_wake(void *context, int error) {
	claim_irq_wait_operation_t *wait = context;
	if(wait_operation_complete(&wait->operation, WAIT_RESULT_REVOKED, error))
		(void)sched_wait_operation_wake(&wait->operation);
	(void)wait_operation_participant_settle(&wait->dependency_participant);
}

static void claim_irq_deadline_expire(void *context, uint64_t generation) {
	claim_irq_wait_operation_t *wait = context;
	if(wait->deadline_generation == generation
			&& wait_operation_complete(&wait->operation, WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(&wait->operation);
	(void)wait_operation_participant_settle(&wait->deadline_participant);
}

static void claim_irq_source_detach(
		wait_operation_participant_t *participant) {
	claim_irq_wait_operation_t *wait = claim_irq_wait_from_participant(participant,
		offsetof(claim_irq_wait_operation_t, source_participant));
	irq_flags_t flags = irq_lock(wait->resource);
	if(wait->source_attached
			&& wait->resource->wait_operation == &wait->operation) {
		wait->resource->wait_operation = NULL;
		wait->source_attached = false;
	}
	irq_unlock(wait->resource, flags);
	if(atomic_load(&wait->callback_owned, ATOMIC_ACQUIRE) == 0)
		(void)wait_operation_participant_settle(participant);
}

static void claim_irq_deadline_detach(
		wait_operation_participant_t *participant) {
	claim_irq_wait_operation_t *wait = claim_irq_wait_from_participant(participant,
		offsetof(claim_irq_wait_operation_t, deadline_participant));
	if(deadline_try_detach(&wait->deadline, wait->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void claim_irq_dependency_detach(
		wait_operation_participant_t *participant) {
	claim_irq_wait_operation_t *wait = claim_irq_wait_from_participant(participant,
		offsetof(claim_irq_wait_operation_t, dependency_participant));
	if(capability_dependency_try_detach(&wait->dependency))
		(void)wait_operation_participant_settle(participant);
}

static void claim_irq_token_detach(
		wait_operation_participant_t *participant) {
	claim_irq_wait_operation_t *wait = claim_irq_wait_from_participant(participant,
		offsetof(claim_irq_wait_operation_t, token_participant));
	if(wait_token_unlink_operation(&wait->token->token, &wait->operation))
		(void)wait_operation_participant_settle(participant);
}

static void claim_irq_operation_release(wait_operation_t *operation) {
	claim_irq_wait_operation_t *wait = container_of(operation,
		claim_irq_wait_operation_t, operation);
	if(wait->deadline_charged
			&& resource_account_debit(operation->account, RESOURCE_DEADLINES, 1) != 0)
		panic("device claim IRQ wait: deadline charge mismatch");
	if(wait->token) wait_token_object_put(wait->token);
	capability_authority_ref_release(&wait->authority);
	if(wait->resource) kobject_put(&wait->resource->object);
}

#ifdef ZERO_HOST_TEST
int device_claim_irq_test_attach_wait_operation(
		device_claim_irq_resource_object_t *resource, resource_account_t *account,
		wait_operation_t **out_operation) {
	if(!resource || !account || !out_operation) return -EINVAL;
	*out_operation = NULL;
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(account, sizeof(claim_irq_wait_operation_t),
		claim_irq_operation_release, &base);
	if(ret != 0) return ret;
	claim_irq_wait_operation_t *wait = container_of(base,
		claim_irq_wait_operation_t, operation);
	deadline_node_init(&wait->deadline);
	capability_dependency_init(&wait->dependency);
	if(!kobject_try_get(&resource->object)) { ret = -EPIPE; goto fail; }
	wait->resource = resource;
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->source_participant, claim_irq_source_detach);
	if(ret != 0) goto fail;
	irq_flags_t flags = irq_lock(resource);
	if(resource->wait_operation) ret = -ENOSPC;
	else {
		wait->source_attached = true;
		resource->wait_operation = &wait->operation;
	}
	irq_unlock(resource, flags);
	if(ret != 0) {
		(void)wait_operation_complete(&wait->operation,
			WAIT_RESULT_THREAD_DEATH, 0);
		wait_operation_reap(1);
		goto fail;
	}
	*out_operation = &wait->operation;
	return 0;

fail:
	wait_operation_put(&wait->operation);
	return ret;
}
#endif

static int claim_irq_wait_result(wait_result_t result, int32_t detail) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_CLOSED: return -EPIPE;
		case WAIT_RESULT_REVOKED: return detail ? detail : -EKEYREVOKED;
		case WAIT_RESULT_CANCELED:
		case WAIT_RESULT_THREAD_DEATH:
		default: return -ECANCELED;
	}
}

static int claim_irq_wait_once(process_t *process, cap_handle_t handle,
		const capability_authority_ref_t *authority,
		device_claim_irq_resource_object_t *resource, uint64_t deadline_ns,
		wait_token_object_t *token) {
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(process->resource_account,
		sizeof(claim_irq_wait_operation_t), claim_irq_operation_release, &base);
	if(ret != 0) return ret;
	claim_irq_wait_operation_t *wait = container_of(base,
		claim_irq_wait_operation_t, operation);
	deadline_node_init(&wait->deadline);
	capability_dependency_init(&wait->dependency);
	if(!kobject_try_get(&resource->object)) { ret = -EPIPE; goto fail; }
	wait->resource = resource;
	if(!kobject_try_get(authority->object)) { ret = -EPIPE; goto fail; }
	wait->authority = *authority;
	if(token && !kobject_try_get(&token->object)) { ret = -EPIPE; goto fail; }
	wait->token = token;
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(process->resource_account,
			RESOURCE_DEADLINES, 1);
		if(ret != 0) goto fail;
		wait->deadline_charged = true;
	}
	ret = sched_wait_operation_install_current(&wait->operation);
	if(ret != 0) goto fail;
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->dependency_participant, claim_irq_dependency_detach);
	if(ret != 0) goto abandon;
	ret = capability_dependency_attach(&process->capabilities, handle,
		&wait->authority, claim_irq_dependency_wake, wait, &wait->dependency);
	if(ret != 0) {
		(void)wait_operation_participant_settle(&wait->dependency_participant);
		goto abandon;
	}
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->source_participant, claim_irq_source_detach);
	if(ret != 0) goto abandon;
	irq_flags_t flags = irq_lock(resource);
	if(resource->outstanding) ret = 1;
	else if(resource->state == CLAIM_IRQ_REVOKING) ret = -EKEYREVOKED;
	else if(resource->wait_operation) ret = -ENOSPC;
	else {
		wait->source_attached = true;
		resource->wait_operation = &wait->operation;
	}
	irq_unlock(resource, flags);
	if(ret != 0) goto abandon;
	if(deadline_ns != UINT64_MAX) {
		wait->deadline_generation = 1;
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->deadline_participant, claim_irq_deadline_detach);
		if(ret != 0) goto abandon;
		ret = deadline_attach(&wait->deadline, deadline_ns,
			wait->deadline_generation, claim_irq_deadline_expire, wait);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->deadline_participant);
			goto abandon;
		}
	}
	if(token) {
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->token_participant, claim_irq_token_detach);
		if(ret != 0) goto abandon;
		ret = wait_token_link_operation(&token->token, &wait->operation);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->token_participant);
			goto abandon;
		}
	}
	if(sched_wait_operation_block_current(&wait->operation)) sched_yield();
	int32_t detail = 0;
	wait_result_t result = sched_wait_operation_finish_current(&wait->operation,
		&detail);
	ret = claim_irq_wait_result(result, detail);
	sched_wait_operation_frame_complete(&wait->operation);
	return ret;

abandon:
	if(ret == 1)
		(void)wait_operation_complete(&wait->operation,
			WAIT_RESULT_CONDITION, 0);
	(void)sched_wait_operation_abandon(&wait->operation);
fail:
	wait_operation_put(&wait->operation);
	return ret == 1 ? 0 : ret;
}

int64_t device_claim_irq_wait_syscall(process_t *process, cap_handle_t handle,
		uintptr_t user_request) {
	zero_experimental_device_irq_wait_request_t request;
	int ret = syscall_descriptor_copy_fixed_version(user_request, &request,
		sizeof(request), ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_NONBLOCK);
	if(ret != 0) return ret;
	if(request.reserved0 != 0 || request.reserved1[0] != 0
			|| request.reserved1[1] != 0) return -EINVAL;
	if((request.flags & ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_NONBLOCK)
			&& (request.deadline_ns != 0 || request.wait_token != 0))
		return -EINVAL;
	device_claim_irq_resource_object_t *resource = NULL;
	ret = lookup(process, handle, ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_WAIT,
		&resource);
	capability_authority_ref_t authority = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		handle, &authority);
	wait_token_object_t *token = NULL;
	while(ret == 0) {
		irq_flags_t lock_flags = irq_lock(resource);
		bool outstanding = resource->outstanding;
		irq_unlock(resource, lock_flags);
		if(outstanding) break;
		if(request.flags & ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_NONBLOCK) {
			ret = -EAGAIN;
			break;
		}
		if(request.deadline_ns != UINT64_MAX
				&& clocksource_ns() >= request.deadline_ns) {
			ret = -ETIMEDOUT;
			break;
		}
		if(!token && request.wait_token != 0) {
			ret = wait_token_capability_bind(process, request.wait_token, &token);
			if(ret != 0) break;
		}
		ret = claim_irq_wait_once(process, handle, &authority, resource,
			request.deadline_ns, token);
		if(ret != 0) break;
	}
	if(!(request.flags & ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_NONBLOCK) && token) {
		wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
			: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
			: (ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
				? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED;
		(void)wait_token_object_finish(token, result);
	}
	if(token) wait_token_object_put(token);
	capability_authority_ref_release(&authority);
	if(resource) kobject_put(&resource->object);
	return ret;
}
