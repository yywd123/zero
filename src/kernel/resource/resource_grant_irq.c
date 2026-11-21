#include <kernel/resource_grant_irq.h>

#include <kernel/deadline.h>
#include <kernel/capability.h>
#include <kernel/external_vector.h>
#include <kernel/sched.h>
#include <kernel/panic.h>
#include <kernel/quota_domain.h>
#include <kernel/sched.h>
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
	uint64_t last_read;
	/* 独立于 state：mask 是"别再来中断"，outstanding 是"有一次没确认的投递"。 */
	bool outstanding; /* 上次 DELIVERY_READ 看到的序号，用于算合并次数 */
	uintptr_t ctrl_data; /* route 阶段给出的 IOAPIC 控制字，注销时要原样交回 */
} resource_grant_irq_entry_t;

typedef struct resource_grant_irq_wait {
	wait_operation_t operation;
	deadline_node_t deadline;
	wait_operation_participant_t source_participant;
	wait_operation_participant_t deadline_participant;
	wait_operation_participant_t cap_participant;
	capability_dependency_t cap_dependency;
	capability_authority_ref_t cap_authority;
	uint32_t slot;
	uint64_t deadline_ns;
	uint64_t deadline_generation;
	bool deadline_charged;
} resource_grant_irq_wait_t;

static resource_grant_irq_entry_t entries[RESOURCE_GRANT_IRQ_CAPACITY];
static wait_operation_t *waiters[RESOURCE_GRANT_IRQ_CAPACITY];
static resource_grant_irq_route_ops_t route_ops;

void resource_grant_irq_set_route_ops(const resource_grant_irq_route_ops_t *ops) {
	route_ops = ops ? *ops : (resource_grant_irq_route_ops_t){0};
}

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
	(void)resource_grant_irq_wait_signal(slot, WAIT_RESULT_REVOKED, 0);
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
		uint8_t vector, uintptr_t ctrl_data) {
	if(vector == 0) return -EINVAL;
	if(find(slot)) return -EBUSY;
	for(uint32_t i = 0; i < RESOURCE_GRANT_IRQ_CAPACITY; i++) {
		if(entries[i].state != RESOURCE_GRANT_IRQ_FREE) continue;
		/*
		 * 先把 handler 注册到该向量（masked），再记账：`irq_unmask()` 只接受
		 * 已注册的 (handler, data)，没注册的话 ARM 必然 -ENOENT。
		 */
		if(route_ops.install && route_ops.install(slot, vector, ctrl_data) != 0)
			return -EIO;
		entries[i] = (resource_grant_irq_entry_t) {
			.slot = slot, .generation = generation, .gsi = gsi,
			.vector = vector, .state = RESOURCE_GRANT_IRQ_MASKED,
			.sequence = 0, .outstanding = false, .ctrl_data = ctrl_data,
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
		resource_grant_irq_wait_t, source_participant);
	uint32_t index = index_of(wait->slot);
	if(index < RESOURCE_GRANT_IRQ_CAPACITY && waiters[index] == &wait->operation)
		waiters[index] = 0;
	/* 每个 participant 自己归还引用；漏了这一步操作永远释放不掉。 */
	(void)wait_operation_participant_settle(participant);
}

static void grant_irq_wait_deadline_detach(
		wait_operation_participant_t *participant) {
	resource_grant_irq_wait_t *wait = container_of(participant,
		resource_grant_irq_wait_t, deadline_participant);
	if(deadline_try_detach(&wait->deadline, wait->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

/* 期限到：与撤销一样只结束操作，真正的状态清理留给 detach/release。 */
static void grant_irq_wait_deadline_expire(void *context, uint64_t generation) {
	resource_grant_irq_wait_t *wait = context;
	if(wait->deadline_generation == generation
			&& wait_operation_complete(&wait->operation,
				WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(&wait->operation);
}

static void grant_irq_wait_release(wait_operation_t *operation) {
	resource_grant_irq_wait_t *wait = container_of(operation,
		resource_grant_irq_wait_t, operation);
	/* 配额按"谁付费谁归还"配对；账户已经记账而这里没退，等于泄漏。 */
	if(wait->deadline_charged
			&& quota_account_debit(operation->account, QUOTA_DEADLINES, 1) != 0)
		panic("resource grant IRQ wait: deadline charge mismatch");
}

/*
 * 关 cap / 撤 cap 也要唤醒等待者：否则驱动在等中断时被撤销，会永远睡下去。
 * 这条依赖挂在 cap 表项上，投递与撤销是两条独立来源，谁先到都可以。
 */
static void grant_irq_cap_wake(void *context, int error) {
	resource_grant_irq_wait_t *wait = context;
	if(wait_operation_complete(&wait->operation, WAIT_RESULT_REVOKED, error))
		(void)sched_wait_operation_wake(&wait->operation);
	(void)wait_operation_participant_settle(&wait->cap_participant);
}

static void grant_irq_cap_detach(wait_operation_participant_t *participant) {
	resource_grant_irq_wait_t *wait = container_of(participant,
		resource_grant_irq_wait_t, cap_participant);
	if(capability_dependency_try_detach(&wait->cap_dependency))
		(void)wait_operation_participant_settle(participant);
}

int resource_grant_irq_wait_bind_cap(wait_operation_t *operation,
		process_t *process, cap_handle_t handle) {
	if(!operation || !process) return -EINVAL;
	resource_grant_irq_wait_t *wait = container_of(operation,
		resource_grant_irq_wait_t, operation);
	int ret = capability_authority_ref_acquire(&process->capabilities, handle,
		&wait->cap_authority);
	if(ret != 0) return ret;
	capability_dependency_init(&wait->cap_dependency);
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->cap_participant, grant_irq_cap_detach);
	if(ret != 0) {
		capability_authority_ref_release(&wait->cap_authority);
		return ret;
	}
	ret = capability_dependency_attach(&process->capabilities, handle,
		&wait->cap_authority, grant_irq_cap_wake, wait, &wait->cap_dependency);
	if(ret != 0) {
		(void)wait_operation_participant_settle(&wait->cap_participant);
		capability_authority_ref_release(&wait->cap_authority);
	}
	return ret;
}

int resource_grant_irq_wait_prepare(quota_account_t *account,
		uint64_t deadline_ns, wait_operation_t **out_operation) {
	if(!account || !out_operation) return -EINVAL;
	*out_operation = NULL;
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(account, sizeof(resource_grant_irq_wait_t),
		grant_irq_wait_release, &base);
	if(ret != 0) return ret;
	resource_grant_irq_wait_t *wait = container_of(base,
		resource_grant_irq_wait_t, operation);
	deadline_node_init(&wait->deadline);
	wait->slot = RESOURCE_GRANT_IRQ_CAPACITY;
	wait->deadline_ns = deadline_ns;
	wait->deadline_generation = 0;
	wait->deadline_charged = false;
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->source_participant, grant_irq_wait_detach);
	if(ret != 0) goto fail;
	if(deadline_ns != UINT64_MAX) {
		/* 带期限的等待单独计费；不带期限的不占 QUOTA_DEADLINES。 */
		ret = quota_account_charge(account, QUOTA_DEADLINES, 1);
		if(ret != 0) goto fail;
		wait->deadline_charged = true;
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->deadline_participant, grant_irq_wait_deadline_detach);
		if(ret != 0) goto fail;
	}
	*out_operation = &wait->operation;
	return 0;

fail:
	/* 只结束操作；participant 的 settle 与配额归还都走释放路径。 */
	(void)wait_operation_complete(&wait->operation, WAIT_RESULT_CANCELED, 0);
	wait_operation_put(&wait->operation);
	return ret;
}

int resource_grant_irq_wait_attach(uint32_t slot, wait_operation_t *operation) {
	if(!operation) return -EINVAL;
	resource_grant_irq_wait_t *wait = container_of(operation,
		resource_grant_irq_wait_t, operation);
	uint32_t index = index_of(slot);
	if(index >= RESOURCE_GRANT_IRQ_CAPACITY) return -EKEYREVOKED;
	if(waiters[index]) return -EBUSY;
	/*
	 * 投递先到、等待后到：不挂等待，让调用者按"已投递"返回。
	 * 这一步和下面的挂接同在一个 grant_lock 临界区里，所以不会与投递竞争。
	 */
	if(entries[index].outstanding) return 1;
	waiters[index] = operation;
	wait->slot = slot;
	if(wait->deadline_ns != UINT64_MAX) {
		wait->deadline_generation = 1;
		int ret = deadline_attach(&wait->deadline, wait->deadline_ns,
			wait->deadline_generation, grant_irq_wait_deadline_expire,
			wait);
		if(ret != 0) {
			waiters[index] = 0;
			wait->slot = RESOURCE_GRANT_IRQ_CAPACITY;
			(void)wait_operation_participant_settle(
				&wait->deadline_participant);
			return ret;
		}
	}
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
	bool won = wait_operation_complete(operation, result, detail);
	/*
	 * 只有装进调度之后才需要唤醒；host 里没有 current thread，install 从未发生
	 * （operation->thread 为空），这一步是 no-op。锁序：调用者可能持 grant_lock，
	 * 所以这里只能取 sched_lock，不能再回头取 grant_lock。
	 */
	(void)sched_wait_operation_wake(operation);
	return won;
}

int resource_grant_irq_detach(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return -EINVAL;
	if(waiters[(uint32_t)(e - entries)])
		(void)resource_grant_irq_wait_signal(slot, WAIT_RESULT_CLOSED, 0);
	e->state = RESOURCE_GRANT_IRQ_FREE;
	/*
	 * 注销 handler 必须排在归还向量之前：否则向量被下一路 grant 复用时会撞上
	 * 旧的 intr_entry（`irq_register_masked` 返回 -EBUSY）。注销失败只可能是
	 * 还有 active 投递在 drain，handler 会被摘掉、向量由 release_slot 归还。
	 */
	if(route_ops.uninstall) (void)route_ops.uninstall(slot, e->vector);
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
	/*
	 * mask 只管"别再送来"，不动 outstanding：ISR 里必须先 mask（电平设备不 mask 就是
	 * 风暴），但那次投递仍然等着被读、被 ACK。撤销才清 outstanding 并唤醒等待者。
	 */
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
	e->outstanding = true;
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
	/* 未确认投递是独立事实：ISR 已经把它 mask 掉了，但记录还在。 */
	if(!e->outstanding || e->sequence <= e->last_read) return -EAGAIN;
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
	if(!e->outstanding) return -EINVAL;
	e->outstanding = false;
	/*
	 * 序号不归零：它是"这路 IRQ 建立以来第几次投递"，单调递增。
	 * 归零会让 DELIVERY_READ 的水位判断永远相等（PS/2 第二次边沿读不出来）。
	 */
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

void resource_grant_irq_wait_abandon(uint32_t slot) {
	uint32_t index = index_of(slot);
	if(index >= RESOURCE_GRANT_IRQ_CAPACITY) return;
	/*
	 * 只摘指针，不动投递记账：outstanding 仍然为真，下一次 WAIT 会立刻返回，
	 * 所以摘掉不会丢事件。不摘的话 waiters[slot] 要等操作被回收才清空，
	 * 周期性 tick 的驱动每次超时后重等同一路 IRQ 都会撞 -EBUSY。
	 */
	waiters[index] = 0;
}

bool resource_grant_irq_pending(uint32_t slot) {
	uint32_t index = index_of(slot);
	return index < RESOURCE_GRANT_IRQ_CAPACITY && entries[index].slot
		&& entries[index].outstanding;
}

bool resource_grant_irq_releasable(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	if(!e) return true;
	return !e->outstanding;
}

resource_grant_irq_state_t resource_grant_irq_state(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	return e ? (resource_grant_irq_state_t)e->state : RESOURCE_GRANT_IRQ_FREE;
}

uint64_t resource_grant_irq_sequence(uint32_t slot) {
	resource_grant_irq_entry_t *e = find(slot);
	return e ? e->sequence : 0;
}
