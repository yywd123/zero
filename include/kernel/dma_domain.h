#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <kernel/dma_iova.h>

/*
 * 候选 DMA domain/requester 状态机（host-only 切片）。
 *
 * 只表达 blocked/allow/quarantine 与 requester attach/detach 的顺序约束；
 * 不编程 VT-d、不持有真实页 pin，也不发布公共 ABI。
 */

#define DMA_DOMAIN_MAX_REQUESTERS 16U

typedef enum dma_domain_state {
	DMA_DOMAIN_BLOCKED = 1,
	DMA_DOMAIN_ALLOWING = 2,
	DMA_DOMAIN_QUARANTINED = 3,
} dma_domain_state_t;

typedef struct dma_domain_requester {
	uint16_t requester_id;
	uint64_t owner_generation;
	bool attached;
} dma_domain_requester_t;

typedef struct dma_domain {
	dma_iova_allocator_t iova;
	uint64_t owner_generation;
	dma_domain_state_t state;
	uint32_t requester_count;
	dma_domain_requester_t requesters[DMA_DOMAIN_MAX_REQUESTERS];
} dma_domain_t;

int dma_domain_init(dma_domain_t *domain, uint64_t iova_base,
		uint64_t iova_limit, uint64_t owner_generation);
int dma_domain_attach(dma_domain_t *domain, uint16_t requester_id,
		uint64_t owner_generation);
int dma_domain_detach(dma_domain_t *domain, uint16_t requester_id,
		uint64_t owner_generation);
int dma_domain_map(dma_domain_t *domain, uint64_t length, uint64_t alignment,
		dma_iova_direction_t direction, uint64_t *out_iova);
int dma_domain_unmap(dma_domain_t *domain, uint64_t iova, uint64_t length);
int dma_domain_allow(dma_domain_t *domain);
int dma_domain_block(dma_domain_t *domain);
void dma_domain_quarantine(dma_domain_t *domain);
dma_domain_state_t dma_domain_state(const dma_domain_t *domain);
uint32_t dma_domain_requester_count(const dma_domain_t *domain);
bool dma_domain_contains(const dma_domain_t *domain, uint64_t iova,
		uint64_t length, dma_iova_direction_t required_direction);
