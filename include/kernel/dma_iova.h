#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * 候选 DMA IOVA ledger（contract 见 doc/roadmap/dma-iova-contract.md）。
 *
 * 这是 host-testable 的纯状态机切片：只管理 domain 内的 device-visible 地址
 * 分配/释放和方向匹配，不触碰 IOMMU 硬件，也不构成公共 ABI。
 */

#define DMA_IOVA_PAGE_SIZE UINT64_C(0x1000)
#define DMA_IOVA_MAX_MAPPINGS 64U

typedef enum dma_iova_direction {
	DMA_IOVA_DIR_TO_DEVICE = 1,
	DMA_IOVA_DIR_FROM_DEVICE = 2,
	DMA_IOVA_DIR_BIDIRECTIONAL = 3,
} dma_iova_direction_t;

typedef struct dma_iova_mapping {
	uint64_t iova;
	uint64_t length;
	uint64_t owner_generation;
	uint64_t binding_identity;
	dma_iova_direction_t direction;
} dma_iova_mapping_t;

typedef struct dma_iova_allocator {
	uint64_t base;
	uint64_t limit; /* exclusive */
	uint32_t count;
	dma_iova_mapping_t mappings[DMA_IOVA_MAX_MAPPINGS]; /* sorted by iova */
} dma_iova_allocator_t;

int dma_iova_init(dma_iova_allocator_t *allocator, uint64_t base,
		uint64_t limit);
int dma_iova_allocate(dma_iova_allocator_t *allocator, uint64_t length,
		uint64_t alignment, uint64_t owner_generation,
		dma_iova_direction_t direction, uint64_t *out_iova);
int dma_iova_release(dma_iova_allocator_t *allocator, uint64_t iova,
		uint64_t length, uint64_t owner_generation);
int dma_iova_bind(dma_iova_allocator_t *allocator, uint64_t iova,
		uint64_t length, uint64_t owner_generation,
		uint64_t binding_identity);
bool dma_iova_contains(const dma_iova_allocator_t *allocator, uint64_t iova,
		uint64_t length, uint64_t owner_generation,
		dma_iova_direction_t required_direction);
uint32_t dma_iova_mapping_count(const dma_iova_allocator_t *allocator);
