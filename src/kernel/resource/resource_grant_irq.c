#include <kernel/resource_grant_irq.h>

#include <kernel/external_vector.h>
#include <kernel/wait_operation.h>
#include <zero/errno.h>

/*
 * 单 CPU 假设之外没有额外锁：调用者（syscall 层）负责串行化，与 grant 引擎一致。
 */

typedef struct resource_grant_irq_entry {
	uint32_t slot;
	uint64_t generation;
	uint32_t gsi;
	uint8_t vector;
	uint8_t state;
	uint64_t sequence;
	uint64_t last_read; /* 上次 DELIVERY_READ 看到的序号，用于算合并次数 */
} resource_grant_irq_entry_t;

typedef struct resource_grant_irq_wait {
	wait_operation_t operation;
	wait_operation_participant_t participant;
	uint32_t slot;
} resource_grant_irq_wait_t;

static resource_grant_irq_entry_t entries[RESOURCE_GRANT_IRQ_CAPACITY];
static wait_operation_t *waiters[RESOURCE_GRANT_IRQ_CAPACITY];

static resource_grant_irq_entry_t *find(uint32_t slot) {
	for(uint32_t i = 0; i < RESOURCE_GRANT_IRQ_CAPACITY; i++)
		if(entries[i].state != RESOURCE_GRANT_IRQ_FREE
				&& entries[i].slot == slot)
			return &entries[i];
	return 0;
}

int resource_grant_irq_release_slot(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EINVAL;
	uint8_t vector = e->vector;
	uint32_t gsi = e->gsi;
	(void)gsi;
	int ret = resource_grant_irq_detach(slot);
	if(ret == 0 && vector) (void)external_vector_retire(vector);
	return ret;
}

int resource_grant_irq_lookup(uint32_t slot, uint32_t *out_gsi,
		uint8_t *out_vector) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EKEYREVOKED;
	if(out_gsi) *out_gsi = e->gsi;
	if(out_vector) *out_vector = e->vector;
	return 0;
}

bool resource_grant_irq_gsi_in_use(uint32_t gsi) {
	for(uint32_t i = 0; i < RESOURCE_GRANT_IRQ_CAPACITY; i++)
		if(entries[i].state != RESOURCE_GRANT_IRQ_FREE && entries[i].gsi == gsi)
			return true;
	return false;
}

int resource_grant_irq_attach(uint32_t slot, uint64_t generation, uint32_t gsi,
		uint8_t vector) {
	if(vector == 0) return -EINVAL;
	if(find(slot)) return -EBUSY;
	for(uint32_t i = 0; i < RESOURCE_GRANT_IRQ_CAPACITY; i++) {
		if(entries[i].state != RESOURCE_GRANT_IRQ_FREE) continue;
		entries[i] = (resource_grant_irq_entry_t) {
			.slot = slot, .generation = generation, .gsi = gsi,
			.vector = vector, .state = RESOURCE_GRANT_IRQ_MASKED,
			.sequence = 0,
		};
		return 0;
	}
	return -ENOSPC;
}

static uint32_t index_of(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	return e ? (uint32_t)(e - entries) : RESOURCE_GRANT_IRQ_CAPACITY;
}

static void grant_irq_wait_detach(wait_operation_participant_t *participant) {
	resource_grant_irq_wait_t *wait = container_of(participant,
		resource_grant_irq_wait_t, participant);
	uint32_t index = index_of(wait->slot);
	if(index < RESOURCE_GRANT_IRQ_CAPACITY && waiters[index] == &wait->operation)
		waiters[index] = 0;
}

static void grant_irq_wait_release(wait_operation_t *operation) {
	(void)operation;
}

int resource_grant_irq_wait_attach(uint32_t slot, quota_account_t *account,
		wait_operation_t **out_operation) {
	if(!account || !out_operation) return -EINVAL;
	uint32_t index = index_of(slot);
	if(index >= RESOURCE_GRANT_IRQ_CAPACITY) return -EKEYREVOKED;
	if(waiters[index]) return -EBUSY;
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(account, sizeof(resource_grant_irq_wait_t),
		grant_irq_wait_release, &base);
	if(ret != 0) return ret;
	resource_grant_irq_wait_t *wait = container_of(base,
		resource_grant_irq_wait_t, operation);
	wait->slot = slot;
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->participant, grant_irq_wait_detach);
	if(ret != 0) {
		(void)wait_operation_complete(&wait->operation, WAIT_RESULT_CLOSED, 0);
		return ret;
	}
	waiters[index] = &wait->operation;
	*out_operation = &wait->operation;
	return 0;
}

bool resource_grant_irq_wait_signal(uint32_t slot, wait_result_t result,
		int32_t detail) {
	uint32_t index = index_of(slot);
	if(index >= RESOURCE_GRANT_IRQ_CAPACITY) return false;
	wait_operation_t *operation = waiters[index];
	if(!operation) return false;
	/* 先摘再唤醒：唤醒会同步走 detach。 */
	waiters[index] = 0;
	return wait_operation_complete(operation, result, detail);
}

int resource_grant_irq_detach(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EINVAL;
	if(waiters[(uint32_t)(e - entries)])
		(void)resource_grant_irq_wait_signal(slot, WAIT_RESULT_CLOSED, 0);
	e->state = RESOURCE_GRANT_IRQ_FREE;
	return 0;
}

int resource_grant_irq_arm(uint32_t slot, const resource_grant_irq_ops_t *ops) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EKEYREVOKED;
	if(e->state != RESOURCE_GRANT_IRQ_MASKED) return -EALREADY;
	if(ops && ops->unmask && ops->unmask(e->vector) != 0) return -EIO;
	e->state = RESOURCE_GRANT_IRQ_ARMED;
	return 0;
}

int resource_grant_irq_mask(uint32_t slot, const resource_grant_irq_ops_t *ops) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EKEYREVOKED;
	if(e->state == RESOURCE_GRANT_IRQ_MASKED) return 0;
	if(ops && ops->mask && ops->mask(e->vector) != 0) return -EIO;
	/* mask 成功才清 outstanding：否则"没投递却记为已处理"。 */
	e->sequence = 0;
	e->state = RESOURCE_GRANT_IRQ_MASKED;
	(void)resource_grant_irq_wait_signal(slot, WAIT_RESULT_REVOKED, 0);
	return 0;
}

int resource_grant_irq_deliver(uint32_t slot, uint64_t *out_sequence) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EKEYREVOKED;
	if(e->state != RESOURCE_GRANT_IRQ_ARMED
			&& e->state != RESOURCE_GRANT_IRQ_OUTSTANDING)
		return -EAGAIN;
	e->sequence++;
	e->state = RESOURCE_GRANT_IRQ_OUTSTANDING;
	if(out_sequence) *out_sequence = e->sequence;
	(void)resource_grant_irq_wait_signal(slot, WAIT_RESULT_CONDITION,
		(int32_t)e->sequence);
	return 0;
}

int resource_grant_irq_delivery_read(uint32_t slot, uint64_t *out_sequence,
		uint32_t *out_gsi, uint32_t *out_coalesced) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EKEYREVOKED;
	if(e->sequence == 0 || e->last_read == e->sequence) return -EAGAIN;
	if(out_sequence) *out_sequence = e->sequence;
	if(out_gsi) *out_gsi = e->gsi;
	if(out_coalesced)
		*out_coalesced = (uint32_t)(e->sequence - e->last_read);
	e->last_read = e->sequence;
	return 0;
}

int resource_grant_irq_ack(uint32_t slot, bool rearm,
		const resource_grant_irq_ops_t *ops) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EKEYREVOKED;
	if(e->state != RESOURCE_GRANT_IRQ_OUTSTANDING) return -EINVAL;
	e->sequence = 0;
	if(!rearm) {
		e->state = RESOURCE_GRANT_IRQ_MASKED;
		return 0;
	}
	if(ops && ops->unmask && ops->unmask(e->vector) != 0) {
		e->state = RESOURCE_GRANT_IRQ_MASKED;
		return -EIO;
	}
	e->state = RESOURCE_GRANT_IRQ_ARMED;
	return 0;
}

bool resource_grant_irq_releasable(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return true;
	return e->state != RESOURCE_GRANT_IRQ_OUTSTANDING;
}

resource_grant_irq_state_t resource_grant_irq_state(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	return e ? (resource_grant_irq_state_t)e->state : RESOURCE_GRANT_IRQ_FREE;
}

uint64_t resource_grant_irq_sequence(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	return e ? e->sequence : 0;
}
