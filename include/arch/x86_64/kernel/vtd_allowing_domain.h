#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <kernel/vtd_allowing.h>

/*
 * VT-d allowing-domain 的 host-only 生命周期候选。
 *
 * 把第二级页表、domain id、context entry 和 requester 绑定收拢到唯一状态机；
 * 不写 IOMMU 寄存器，不修改 production activation 的 root/context，也不发布
 * 公共 ABI。backend 只提供可注入的 publish/context/invalidation 成功证据。
 *
 * 固定顺序：
 *   create table/domain -> map roles（仅 CREATED） -> attach requesters（仍 blocked）
 *   -> publish table -> install context -> invalidate context -> invalidate IOTLB
 *   -> ALLOWING
 *   -> block context -> invalidate context -> invalidate IOTLB -> BLOCKED
 *   -> detach -> unmap -> destroy
 *
 * domain id 由 pool 单调分配，boot lifetime 不复用；同一 unit 的 requester 只能
 * 属于一个 domain。partial allow 失败时对已安装 requester 执行 best-effort
 * block + invalidation：清理成功回到 ATTACHED（仍 blocked），清理失败才进入
 * terminal QUARANTINED 并保留全部 table/mapping/requester/pins。block 失败会尝试
 * 所有 requester 并记录 mask，同样在证据不完整时 quarantine。
 */

#define VTD_ALLOWING_DOMAIN_MAX_REQUESTERS 16U
#define VTD_ALLOWING_DOMAIN_POOL_REQUESTERS 256U

typedef enum vtd_allowing_domain_state {
	VTD_ALLOWING_DOMAIN_CREATED = 1,
	VTD_ALLOWING_DOMAIN_ATTACHED = 2,
	VTD_ALLOWING_DOMAIN_ALLOWING = 3,
	VTD_ALLOWING_DOMAIN_BLOCKED = 4,
	VTD_ALLOWING_DOMAIN_QUARANTINED = 5,
	VTD_ALLOWING_DOMAIN_RELEASED = 6,
} vtd_allowing_domain_state_t;

typedef enum vtd_allowing_domain_step {
	VTD_ALLOWING_STEP_NONE = 0,
	VTD_ALLOWING_STEP_PUBLISH_TABLE,
	VTD_ALLOWING_STEP_INSTALL_CONTEXT,
	VTD_ALLOWING_STEP_INVALIDATE_CONTEXT,
	VTD_ALLOWING_STEP_INVALIDATE_IOTLB,
	VTD_ALLOWING_STEP_BLOCK_CONTEXT,
} vtd_allowing_domain_step_t;

typedef struct vtd_allowing_domain_receipt {
	int first_error;
	int cleanup_error;
	uint8_t failed_step;
	uint32_t requester_attempted_mask;
	uint32_t requester_installed_mask;
	uint32_t requester_block_attempted_mask;
	uint32_t requester_blocked_mask;
	uint32_t requester_cleanup_failed_mask;
	bool publish_done;
	bool context_invalidated;
	bool iotlb_invalidated;
	bool cleanup_failed;
} vtd_allowing_domain_receipt_t;

/*
 * Per-unit canonical allocator/ownership table。调用者零初始化；domain id 从 2
 * 单调递增且永不复用，requester_owner 以 per-unit requester_id 槽记录占用
 * domain id（domain_id==0 表示空槽），支持 plan 显式 requester 和 A2 deferred
 * audit 两种入口。
 */
typedef struct vtd_allowing_requester_owner {
	uint16_t requester_id;
	uint16_t domain_id;
} vtd_allowing_requester_owner_t;

typedef struct vtd_allowing_domain_pool {
	uint32_t next_domain_id[DMAR_MAX_DRHDS];
	vtd_allowing_requester_owner_t requester_owner[DMAR_MAX_DRHDS]
		[VTD_ALLOWING_DOMAIN_POOL_REQUESTERS];
} vtd_allowing_domain_pool_t;

typedef struct vtd_allowing_backend {
	int (*publish_table)(void *private, const vtd_sl_table_t *table);
	int (*install_context)(void *private, size_t unit,
			uint16_t requester_id, uint16_t domain_id,
			uint64_t low, uint64_t high);
	int (*block_context)(void *private, size_t unit,
			uint16_t requester_id, uint16_t domain_id);
	int (*invalidate_context)(void *private, size_t unit);
	int (*invalidate_iotlb)(void *private, size_t unit, uint16_t domain_id);
	void *private;
} vtd_allowing_backend_t;

typedef struct vtd_allowing_domain {
	vtd_allowing_domain_pool_t *pool;
	const vtd_activation_plan_t *plan;
	size_t unit;
	uint16_t domain_id;
	uint64_t owner_generation;
	uint16_t requester_ids[VTD_ALLOWING_DOMAIN_MAX_REQUESTERS];
	uint32_t requester_count;
	uint64_t context_low;
	uint64_t context_high;
	vtd_sl_table_t table;
	vtd_allowing_backend_t backend;
	vtd_allowing_domain_receipt_t receipt;
	vtd_allowing_domain_state_t state;
} vtd_allowing_domain_t;

int vtd_allowing_domain_init(vtd_allowing_domain_t *domain,
		vtd_allowing_domain_pool_t *pool,
		const vtd_activation_plan_t *plan, size_t unit,
		uint64_t owner_generation,
		const vtd_table_page_allocator_t *allocator,
		const vtd_allowing_backend_t *backend);
int vtd_allowing_domain_attach(vtd_allowing_domain_t *domain,
		uint16_t requester_id, const vtd_requester_audit_t *audit,
		uint64_t owner_generation);
int vtd_allowing_domain_detach(vtd_allowing_domain_t *domain,
		uint16_t requester_id, uint64_t owner_generation);
int vtd_allowing_domain_map(vtd_allowing_domain_t *domain, uint64_t iova,
		uintptr_t physical, dma_iova_direction_t direction,
		uint64_t owner_generation);
int vtd_allowing_domain_unmap(vtd_allowing_domain_t *domain, uint64_t iova,
		uint64_t owner_generation);
int vtd_allowing_domain_allow(vtd_allowing_domain_t *domain,
		uint64_t owner_generation);
int vtd_allowing_domain_block(vtd_allowing_domain_t *domain,
		uint64_t owner_generation);
int vtd_allowing_domain_destroy(vtd_allowing_domain_t *domain,
		uint64_t owner_generation);
vtd_allowing_domain_state_t vtd_allowing_domain_state(
		const vtd_allowing_domain_t *domain);
uint32_t vtd_allowing_domain_requester_count(
		const vtd_allowing_domain_t *domain);
int vtd_allowing_domain_receipt_read(const vtd_allowing_domain_t *domain,
		vtd_allowing_domain_receipt_t *receipt);
