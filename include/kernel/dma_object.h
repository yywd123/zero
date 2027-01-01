#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <kernel/dma_iova.h>

/*
 * 候选 DMA object（host-only 切片，contract 见 doc/roadmap/dma-iova-contract.md）。
 *
 * 只负责固定范围的 page pin 记账、引用计数和 ACTIVE/QUARANTINED/RELEASED
 * 终态；不持有真实 memory object，不执行真实 page pin，也不发布公共 ABI。
 */

#define DMA_OBJECT_PAGE_SIZE DMA_IOVA_PAGE_SIZE
#define DMA_OBJECT_MAX_PAGES 1024U

typedef enum dma_object_state {
	DMA_OBJECT_ACTIVE = 1,
	DMA_OBJECT_QUARANTINED = 2,
	DMA_OBJECT_RELEASED = 3,
} dma_object_state_t;

/*
 * 受权 memory object/slice 的抽象 pin 后端。pin_page 的 page_index 是
 * backing 的绝对页号；部分失败由 dma_object 反向回滚。
 */
typedef struct dma_object_backend {
	int (*pin_page)(void *context, uint64_t page_index,
			dma_iova_direction_t direction);
	void (*unpin_page)(void *context, uint64_t page_index,
			dma_iova_direction_t direction);
} dma_object_backend_t;

typedef struct dma_object {
	dma_object_backend_t backend;
	void *backend_context;
	uint64_t identity;
	uint64_t owner_generation;
	uint64_t backing_offset;
	uint64_t length;
	dma_iova_direction_t direction;
	uint32_t page_count;
	uint32_t pinned_pages;
	uint32_t references;
	dma_object_state_t state;
	uint16_t page_pins[DMA_OBJECT_MAX_PAGES];
} dma_object_t;

int dma_object_create(dma_object_t *object,
		const dma_object_backend_t *backend, void *backend_context,
		uint64_t identity, uint64_t owner_generation,
		uint64_t backing_offset, uint64_t length,
		dma_iova_direction_t direction);
int dma_object_get(dma_object_t *object);
int dma_object_release(dma_object_t *object);
int dma_object_quarantine(dma_object_t *object);
dma_object_state_t dma_object_state(const dma_object_t *object);
uint32_t dma_object_page_count(const dma_object_t *object);
uint32_t dma_object_pinned_pages(const dma_object_t *object);
uint32_t dma_object_references(const dma_object_t *object);
uint16_t dma_object_page_pin_count(const dma_object_t *object,
		uint32_t page_index);
