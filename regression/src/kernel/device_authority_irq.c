#include <kernel/synthetic_device.h>

#include "device_authority_internal.h"

#include <kernel/device_irq_route.h>
#include <kernel/external_vector.h>
#include <kernel/process.h>

#include <utils/debug.h>

struct intr_regs_frame *synthetic_irq_dispatch(struct intr_regs_frame *frame,
		void *data) {
	synthetic_device_resource_t *resource = data;
	synthetic_device_wake_batch_t batch = {0};
	irq_flags_t flags = synthetic_lock();
	bool revoking = resource->claim->revoking
		|| resource->irq_state == DEVICE_IRQ_REVOKING
		|| resource->irq_state == DEVICE_IRQ_DETACHED;
	synthetic_unlock(flags);
	if(revoking) return frame;
	int mask_ret = device_irq_mask(resource->irq_vector,
		synthetic_irq_dispatch, resource);
	flags = synthetic_lock();
	bool queue_cleanup = false;
	if(mask_ret != 0) {
		resource->irq_state = DEVICE_IRQ_FAULTED;
		resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_MASK;
		resource->claim->revoking = true;
		queue_cleanup = true;
	} else if((resource->irq_state == DEVICE_IRQ_UNMASK_PREPARED
			|| resource->irq_state == DEVICE_IRQ_UNMASKED
			|| resource->irq_state == DEVICE_IRQ_MASK_PREPARED)
			&& !resource->claim->revoking) {
		resource->irq_state = DEVICE_IRQ_PENDING_MASKED;
		if(resource->irq_sequence != UINT64_MAX) resource->irq_sequence++;
		device_authority_collect_resource_waiters_locked(resource, &batch);
	}
	synthetic_unlock(flags);
	if(queue_cleanup && !device_authority_claim_queue_cleanup(resource->claim))
		panic("synthetic device: IRQ fault cleanup debt lost claim");
	device_authority_wake_waiters(&batch, WAIT_RESULT_CONDITION);
	return frame;
}

int synthetic_revoke_irq(synthetic_device_claim_t *claim) {
	synthetic_device_resource_t *resource = claim->irq_resource;
	if(!resource) return 0;
	irq_flags_t flags = synthetic_lock();
	if(resource->irq_state == DEVICE_IRQ_UNMASK_PREPARED) {
		resource->irq_state = DEVICE_IRQ_REVOKING;
		resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_MASK;
		synthetic_unlock(flags);
		return -EBUSY;
	}
	if(resource->irq_state != DEVICE_IRQ_REVOKING) {
		resource->irq_state = DEVICE_IRQ_REVOKING;
		if(resource->irq_cleanup_debt == DEVICE_IRQ_DEBT_NONE)
			resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_MASK;
	}
	device_irq_cleanup_debt_t debt = resource->irq_cleanup_debt;
	synthetic_unlock(flags);

	int ret = 0;
	if(debt == DEVICE_IRQ_DEBT_MASK) {
		ret = device_irq_mask(resource->irq_vector,
			synthetic_irq_dispatch, resource);
		if(ret != 0) return ret;
		flags = synthetic_lock();
		resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_UNREGISTER;
		synthetic_unlock(flags);
		debt = DEVICE_IRQ_DEBT_UNREGISTER;
	}
	if(debt == DEVICE_IRQ_DEBT_UNREGISTER) {
		ret = device_irq_unregister(resource->irq_vector,
			synthetic_irq_dispatch, resource);
		if(ret != 0 && ret != -ENOENT) return ret;
		flags = synthetic_lock();
		resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_VECTOR;
		synthetic_unlock(flags);
		debt = DEVICE_IRQ_DEBT_VECTOR;
	}
	if(debt == DEVICE_IRQ_DEBT_VECTOR) {
		ret = external_vector_release(resource->irq_vector);
		if(ret != 0 && ret != -ENOENT) return ret;
		flags = synthetic_lock();
		resource->irq_vector_allocated = false;
		resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_NONE;
		resource->irq_state = DEVICE_IRQ_DETACHED;
		synthetic_unlock(flags);
	}
	return 0;
}

int device_irq_probe(synthetic_device_resource_t *resource,
		process_t *process, uint64_t *out_sequence) {
	int ret = device_authority_resource_validate(resource, process);
	if(ret != 0) return ret == -EPIPE ? -EKEYREVOKED : ret;
	irq_flags_t flags = synthetic_lock();
	if(resource->authority.resource.type != DEVICE_V1_RESOURCE_IRQ
			|| resource->irq_state == DEVICE_IRQ_DETACHED
			|| resource->irq_state == DEVICE_IRQ_REVOKING
			|| resource->irq_state == DEVICE_IRQ_FAULTED)
		ret = -EKEYREVOKED;
	else if(resource->irq_sequence == resource->irq_acknowledged_sequence)
		ret = -EAGAIN;
	else *out_sequence = resource->irq_sequence;
	synthetic_unlock(flags);
	return ret;
}

typedef enum device_irq_unmask_operation {
	DEVICE_IRQ_UNMASK_ARM,
	DEVICE_IRQ_UNMASK_ACK,
} device_irq_unmask_operation_t;

static int device_irq_unmask_transaction(
		synthetic_device_resource_t *resource, uint64_t sequence,
		device_irq_unmask_operation_t operation) {
	irq_flags_t flags = synthetic_lock();
	int ret = 0;
	device_irq_state_t rollback_state = operation == DEVICE_IRQ_UNMASK_ARM
		? DEVICE_IRQ_MASKED : DEVICE_IRQ_PENDING_MASKED;
	if(resource->claim->revoking || resource->irq_state == DEVICE_IRQ_DETACHED
			|| resource->irq_state == DEVICE_IRQ_REVOKING)
		ret = -EKEYREVOKED;
	else if(resource->irq_state == DEVICE_IRQ_FAULTED) ret = -EIO;
	else if(operation == DEVICE_IRQ_UNMASK_ARM
			&& resource->irq_state != DEVICE_IRQ_MASKED) ret = -EALREADY;
	else if(operation == DEVICE_IRQ_UNMASK_ACK
			&& resource->irq_state != DEVICE_IRQ_PENDING_MASKED) ret = -EAGAIN;
	else if(sequence != resource->irq_sequence) ret = -ESTALE;
	else if(operation == DEVICE_IRQ_UNMASK_ACK
			&& sequence == resource->irq_acknowledged_sequence) ret = -EAGAIN;
	else resource->irq_state = DEVICE_IRQ_UNMASK_PREPARED;
	synthetic_unlock(flags);
	if(ret != 0) return ret;

	ret = device_irq_unmask(resource->irq_vector,
		synthetic_irq_dispatch, resource);
	bool compensate_mask = false;
	flags = synthetic_lock();
	if(resource->irq_state == DEVICE_IRQ_UNMASK_PREPARED) {
		if(ret == 0) {
			resource->irq_state = DEVICE_IRQ_UNMASKED;
			if(operation == DEVICE_IRQ_UNMASK_ACK)
				resource->irq_acknowledged_sequence = sequence;
		} else resource->irq_state = rollback_state;
	} else if(ret == 0 && resource->irq_state == DEVICE_IRQ_PENDING_MASKED
			&& !resource->claim->revoking) {
		if(operation == DEVICE_IRQ_UNMASK_ACK)
			resource->irq_acknowledged_sequence = sequence;
	} else if(ret == 0) {
		resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_MASK;
		compensate_mask = true;
		ret = -EKEYREVOKED;
	}
	synthetic_unlock(flags);

	if(compensate_mask) {
		int mask_ret = device_irq_mask(resource->irq_vector,
			synthetic_irq_dispatch, resource);
		flags = synthetic_lock();
		if(mask_ret != 0) {
			resource->irq_state = DEVICE_IRQ_FAULTED;
			resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_MASK;
		} else if(resource->irq_state == DEVICE_IRQ_REVOKING) {
			resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_UNREGISTER;
		}
		synthetic_unlock(flags);
		if(mask_ret != 0
				&& !device_authority_claim_queue_cleanup(resource->claim))
			panic("synthetic device: IRQ unmask compensation debt lost claim");
	}
	return ret;
}

int device_irq_arm_syscall(process_t *process, cap_handle_t handle,
		uint64_t acknowledged_sequence) {
	synthetic_device_resource_t *resource = NULL;
	int ret = device_authority_irq_resource_lookup(process, handle,
		CAP_RIGHT_DEVICE_IRQ_ARM, &resource);
	if(ret == 0) ret = device_authority_resource_validate(resource, process);
	if(ret == 0) ret = device_irq_unmask_transaction(resource,
		acknowledged_sequence, DEVICE_IRQ_UNMASK_ARM);
	if(resource) kobject_put(&resource->object);
	return ret;
}

int device_irq_mask_syscall(process_t *process, cap_handle_t handle) {
	synthetic_device_resource_t *resource = NULL;
	int ret = device_authority_irq_resource_lookup(process, handle,
		CAP_RIGHT_DEVICE_IRQ_MASK, &resource);
	if(ret == 0) ret = device_authority_resource_validate(resource, process);
	device_irq_state_t rollback_state = DEVICE_IRQ_DETACHED;
	if(ret == 0) {
		irq_flags_t flags = synthetic_lock();
		if(resource->claim->revoking || resource->irq_state == DEVICE_IRQ_DETACHED
				|| resource->irq_state == DEVICE_IRQ_REVOKING) ret = -EKEYREVOKED;
		else if(resource->irq_state == DEVICE_IRQ_FAULTED) ret = -EIO;
		else if(resource->irq_state == DEVICE_IRQ_MASKED
				|| resource->irq_state == DEVICE_IRQ_PENDING_MASKED) ret = 1;
		else if(resource->irq_state == DEVICE_IRQ_UNMASKED) {
			rollback_state = resource->irq_state;
			resource->irq_state = DEVICE_IRQ_MASK_PREPARED;
		} else ret = -EBUSY;
		synthetic_unlock(flags);
	}
	if(ret == 0) {
		ret = device_irq_mask(resource->irq_vector,
			synthetic_irq_dispatch, resource);
		irq_flags_t flags = synthetic_lock();
		if(resource->irq_state == DEVICE_IRQ_MASK_PREPARED)
			resource->irq_state = ret == 0 ? DEVICE_IRQ_MASKED : rollback_state;
		synthetic_unlock(flags);
	}
	if(ret == 1) ret = 0;
	if(resource) kobject_put(&resource->object);
	return ret;
}

int device_irq_ack_and_unmask_syscall(process_t *process,
		cap_handle_t handle, uint64_t sequence) {
	if(sequence == 0) return -EINVAL;
	synthetic_device_resource_t *resource = NULL;
	int ret = device_authority_irq_resource_lookup(process, handle,
		CAP_RIGHT_DEVICE_IRQ_ACK_AND_UNMASK, &resource);
	if(ret == 0) ret = device_authority_resource_validate(resource, process);
	if(ret == 0) ret = device_irq_unmask_transaction(resource, sequence,
		DEVICE_IRQ_UNMASK_ACK);
	if(resource) kobject_put(&resource->object);
	return ret;
}
