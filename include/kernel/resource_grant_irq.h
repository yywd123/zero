#pragma once

#include <kernel/capability.h>
#include <kernel/process.h>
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

/*
 * 路由注册/注销的注入点。
 *
 * A2-c2 只做了"分配向量 + 写 IOAPIC"，但 `irq_unmask()` 要求该向量上已经注册
 * 过**同一** handler/data，否则返回 -ENOENT（ARM 永远失败、中断永远到不了）。
 * 注册本身要拿设备的 controller/ctrl_data，属于 syscall 层的事实，因此由
 * resource_grant_object.c 在 CREATE 路径装进来；host 测试不注入，状态机照常可测。
 */
typedef struct resource_grant_irq_route_ops {
	int (*install)(uint32_t slot, uint8_t vector, uintptr_t ctrl_data);
	int (*uninstall)(uint32_t slot, uint8_t vector);
} resource_grant_irq_route_ops_t;

void resource_grant_irq_set_route_ops(const resource_grant_irq_route_ops_t *ops);

/* 建立一路状态：slot 由 grant 引擎分配，gsi/vector/ctrl_data 由 route 阶段给出。 */
/* 同一 GSI 不允许被两路活跃 grant 路由（不共享中断）。 */
bool resource_grant_irq_gsi_in_use(uint32_t gsi);
/* 读回某 slot 的 gsi/vector；不存在返回 -EKEYREVOKED。 */
int resource_grant_irq_lookup(uint32_t slot, uint32_t *out_gsi, uint8_t *out_vector);

int resource_grant_irq_attach(uint32_t slot, uint64_t generation, uint32_t gsi,
		uint8_t vector, uintptr_t ctrl_data);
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

/* 等待挂到 slot：投递/撤销都会唤醒；detach 负责清掉 slot 上的指针。
 *
 * 分两步，因为锁序只允许一个方向：
 *   prepare（不持锁，按进程配额建操作、可带期限）
 *   → sched_wait_operation_install_current（不持锁）
 *   → attach（持 grant_lock 挂到 slot，同时判定"投递是否先到"）
 *
 * attach 返回 1 表示已经有一次未读投递——等待没挂上，调用者不阻塞、按成功返回；
 * 返回 0 表示已挂上。prepare 出来的操作无论走得通哪条路都由调用者 put 收尾。 */
int resource_grant_irq_wait_prepare(quota_account_t *account,
		uint64_t deadline_ns, wait_operation_t **out_operation);
/* 把等待也挂到 cap 上：关 cap / 撤 cap 时唤醒（WAIT_RESULT_REVOKED）。 */
int resource_grant_irq_wait_bind_cap(wait_operation_t *operation,
		process_t *process, cap_handle_t handle);

int resource_grant_irq_wait_attach(uint32_t slot,
		wait_operation_t *operation);
bool resource_grant_irq_wait_signal(uint32_t slot, wait_result_t result,
		int32_t detail);

/* 撤销前的后置条件：没有残留 outstanding 才允许撤（否则调用者返回 -EBUSY）。 */
bool resource_grant_irq_releasable(uint32_t slot);
/* 有未被 ACK 的投递：WAIT 的判据。序号是单调的，不能用它当"有新事件"。 */
bool resource_grant_irq_pending(uint32_t slot);
/* WAIT 返回时摘掉自己的等待者指针（不改 outstanding，不丢事件）。 */
void resource_grant_irq_wait_abandon(uint32_t slot);
resource_grant_irq_state_t resource_grant_irq_state(uint32_t slot);
uint64_t resource_grant_irq_sequence(uint32_t slot);
