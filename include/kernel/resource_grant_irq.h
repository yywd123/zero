#pragma once

#include <kernel/quota_account.h>
#include <kernel/wait.h>
#include <kernel/wait_operation.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * 按 grant slot 维护的一路 IRQ 运行时状态。
 *
 * 与 claim 时代的差别只有"状态归谁"：claim 把状态挂在 claim 授权对象上，
 * 这里挂在 grant slot 上，因此不依赖任何设备身份。
 *
 * 这一步只做状态迁移与后置条件判定，真正碰硬件的 mask/unmask 由调用者注入，
 * 以便 host 覆盖所有迁移（包括非法迁移与撤销时的占用）。
 */

#define RESOURCE_GRANT_IRQ_CAPACITY 64

typedef enum resource_grant_irq_state {
	RESOURCE_GRANT_IRQ_FREE = 0,
	RESOURCE_GRANT_IRQ_MASKED,
	RESOURCE_GRANT_IRQ_ARMED,
	RESOURCE_GRANT_IRQ_OUTSTANDING,
} resource_grant_irq_state_t;

typedef struct resource_grant_irq_ops {
	int (*mask)(uint8_t vector);
	int (*unmask)(uint8_t vector);
} resource_grant_irq_ops_t;

/* 建立一路状态：slot 由 grant 引擎分配，gsi/vector 由 route 阶段给出。 */
/* 同一 GSI 不允许被两路活跃 grant 路由（不共享中断）。 */
bool resource_grant_irq_gsi_in_use(uint32_t gsi);
/* 读回某 slot 的 gsi/vector；不存在返回 -EKEYREVOKED。 */
int resource_grant_irq_lookup(uint32_t slot, uint32_t *out_gsi, uint8_t *out_vector);

int resource_grant_irq_attach(uint32_t slot, uint64_t generation, uint32_t gsi,
		uint8_t vector);
int resource_grant_irq_detach(uint32_t slot);
/* 释放 grant slot 时调用：解绑该 slot 的 IRQ 状态并归还向量。 */
int resource_grant_irq_release_slot(uint32_t slot);

/* MASKED → ARMED：unmask 成功才算数，失败保持 MASKED。 */
int resource_grant_irq_arm(uint32_t slot, const resource_grant_irq_ops_t *ops);
/* ARMED/OUTSTANDING → MASKED；outstanding 时先清再 mask。 */
int resource_grant_irq_mask(uint32_t slot, const resource_grant_irq_ops_t *ops);
/* 投递：返回本次投递序号；不在 ARMED/OUTSTANDING 时返回 -EAGAIN。 */
int resource_grant_irq_deliver(uint32_t slot, uint64_t *out_sequence);
/* 确认：REARM 回到 ARMED（unmask 失败则 MASKED），KEEP 停在 MASKED。 */
/* 读一次投递：无未读投递时 -EAGAIN；coalesced 是自上次读取以来合并的次数。 */
int resource_grant_irq_delivery_read(uint32_t slot, uint64_t *out_sequence,
		uint32_t *out_gsi, uint32_t *out_coalesced);

int resource_grant_irq_ack(uint32_t slot, bool rearm,
		const resource_grant_irq_ops_t *ops);

/* 等待挂到 slot：投递/撤销都会唤醒；detach 负责清掉 slot 上的指针。 */
int resource_grant_irq_wait_attach(uint32_t slot, quota_account_t *account,
		wait_operation_t **out_operation);
bool resource_grant_irq_wait_signal(uint32_t slot, wait_result_t result,
		int32_t detail);

/* 撤销前的后置条件：没有残留 outstanding 才允许撤（否则调用者返回 -EBUSY）。 */
bool resource_grant_irq_releasable(uint32_t slot);
resource_grant_irq_state_t resource_grant_irq_state(uint32_t slot);
uint64_t resource_grant_irq_sequence(uint32_t slot);
