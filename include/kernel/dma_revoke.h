#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <kernel/dma_domain.h>
#include <kernel/dma_object.h>

/*
 * 候选 DMA 撤销编排（host-only 切片）。
 *
 * 按 doc/roadmap/dma-iova-contract.md 的固定顺序执行一次 teardown；外部硬件
 * 步骤由可注入 backend 提供，每一步都要返回成功证据。任何一步失败都进入
 * quarantine 并保留 pins/mapping，绝不继续 unmap/unpin 或伪装 RELEASED。
 *
 * mask_interrupt 可以为 NULL：表示该 claim 没有持有任何中断（例如 D2 的
 * polling profile）；其余回调是必需的成功证据。
 */

typedef enum dma_revoke_state {
	DMA_REVOKE_IDLE = 1,
	DMA_REVOKE_STOP_NEW_IO,
	DMA_REVOKE_QUIESCE_DRIVER,
	DMA_REVOKE_MASK_INTERRUPT,
	DMA_REVOKE_DISABLE_BUS_MASTER,
	DMA_REVOKE_STOP_DEVICE,
	DMA_REVOKE_DETACH_REQUESTER,
	DMA_REVOKE_INVALIDATE_IOTLB,
	DMA_REVOKE_UNMAP,
	DMA_REVOKE_UNPIN,
	DMA_REVOKE_RELEASED,
	DMA_REVOKE_QUARANTINED,
} dma_revoke_state_t;

typedef struct dma_revoke_ops {
	/* 撤销 driver BAR/执行权并等待本地/远端 TLB 完成。 */
	int (*quiesce_driver)(void *context);
	/* mask 后必须确认中断不再投递；没有 IRQ 的 profile 可为 NULL。 */
	int (*mask_interrupt)(void *context);
	/* 关闭 bus master 并完成 readback 证明。 */
	int (*disable_bus_master)(void *context);
	/* 停止/复位设备并确认 idle。 */
	int (*stop_device)(void *context);
	/* 等待 IOTLB completion。 */
	int (*invalidate_iotlb)(void *context);
} dma_revoke_ops_t;

typedef struct dma_revoke {
	dma_domain_t *domain;
	dma_object_t *object;
	void *context;
	uint64_t owner_generation;
	uint16_t requester_id;
	uint64_t iova;
	uint64_t length;
	dma_revoke_state_t state;
	dma_revoke_ops_t ops;
} dma_revoke_t;

#define DMA_DOMAIN_REVOKE_MAX_ENTRIES 32U

typedef struct dma_revoke_entry {
	dma_object_t *object;
	uint64_t iova;
	uint64_t length;
} dma_revoke_entry_t;

/*
 * 同一 domain 的全量 teardown 候选：一次 hardware 顺序后对 entries 中全部
 * mapping/object 执行 unmap/unpin。调用者必须保证 entries 覆盖该 domain
 * 当前的全部 mapping，避免撤销后留下未处理的 DMA view。
 *
 * 任一失败进入 QUARANTINED：hardware 步骤失败保留全部 mapping/pins；
 * unmap/unpin 阶段失败不回滚已经完成的递减步骤，但停止继续释放、保留尚未
 * 释放对象的 pins，绝不发布 RELEASED。
 */
typedef struct dma_domain_revoke {
	dma_domain_t *domain;
	void *context;
	uint64_t owner_generation;
	uint16_t requester_id;
	size_t count;
	dma_revoke_entry_t entries[DMA_DOMAIN_REVOKE_MAX_ENTRIES];
	dma_revoke_state_t state;
	dma_revoke_ops_t ops;
} dma_domain_revoke_t;

int dma_revoke_init(dma_revoke_t *revoke, dma_domain_t *domain,
		dma_object_t *object, uint64_t owner_generation,
		uint16_t requester_id, uint64_t iova, uint64_t length,
		void *context, const dma_revoke_ops_t *ops);
int dma_revoke_run(dma_revoke_t *revoke);
dma_revoke_state_t dma_revoke_state(const dma_revoke_t *revoke);

int dma_domain_revoke_init(dma_domain_revoke_t *revoke,
		dma_domain_t *domain, const dma_revoke_entry_t *entries,
		size_t count, uint64_t owner_generation, uint16_t requester_id,
		void *context, const dma_revoke_ops_t *ops);
int dma_domain_revoke_run(dma_domain_revoke_t *revoke);
dma_revoke_state_t dma_domain_revoke_state(
		const dma_domain_revoke_t *revoke);
