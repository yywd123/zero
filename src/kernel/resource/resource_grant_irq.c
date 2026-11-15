#include <kernel/resource_grant_irq.h>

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
} resource_grant_irq_entry_t;

static resource_grant_irq_entry_t entries[RESOURCE_GRANT_IRQ_CAPACITY];

static resource_grant_irq_entry_t *find(uint32_t slot) {
	for(uint32_t i = 0; i < RESOURCE_GRANT_IRQ_CAPACITY; i++)
		if(entries[i].state != RESOURCE_GRANT_IRQ_FREE
				&& entries[i].slot == slot)
			return &entries[i];
	return 0;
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

int resource_grant_irq_detach(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EINVAL;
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
