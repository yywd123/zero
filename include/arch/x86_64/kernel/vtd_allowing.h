#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <kernel/dma_iova.h>
#include <kernel/vtd.h>

/*
 * VT-d allowing-domain 的第二级页表候选（host-only 切片）。
 *
 * 只构造和查询 legacy mode 下 3-level（39-bit AGAW）或 4-level（48-bit AGAW）
 * 的第二级页表、4 KiB leaf 权限和 context entry；不写 IOMMU 寄存器、不改
 * production activation 的 root/context 表，也不发布公共 ABI。
 *
 * map/unmap 以单个 4 KiB page 为单位；iova 与 physical 必须页对齐。中间页表
 * 条目固定 RW，leaf 权限只由 dma_iova_direction_t 决定：
 *   TO_DEVICE      -> R
 *   FROM_DEVICE    -> W
 *   BIDIRECTIONAL  -> R|W
 * 不生成大页（PS）条目；unmap 只清除 leaf，空中间页保留到 destroy。
 */

#define VTD_SL_PAGE_SIZE UINT64_C(0x1000)
#define VTD_SL_TABLE_MAX_PAGES 64U

typedef struct vtd_sl_table_page {
	uintptr_t physical;
	void *virtual_address;
	uint8_t level;
} vtd_sl_table_page_t;

typedef struct vtd_sl_table {
	vtd_table_page_allocator_t allocator;
	uint8_t levels;
	uint8_t address_width_bits;
	uint8_t physical_address_width_bits;
	bool require_dma32_table_pages;
	uint16_t page_count;
	uint32_t mapping_count;
	vtd_sl_table_page_t pages[VTD_SL_TABLE_MAX_PAGES];
} vtd_sl_table_t;

int vtd_sl_table_init(vtd_sl_table_t *table,
		const vtd_activation_plan_t *plan, size_t unit,
		const vtd_table_page_allocator_t *allocator);
void vtd_sl_table_destroy(vtd_sl_table_t *table);
int vtd_sl_table_map(vtd_sl_table_t *table, uint64_t iova,
		uintptr_t physical, dma_iova_direction_t direction);
int vtd_sl_table_unmap(vtd_sl_table_t *table, uint64_t iova);
int vtd_sl_table_translate(const vtd_sl_table_t *table, uint64_t iova,
		uintptr_t *out_physical, dma_iova_direction_t *out_direction);
uintptr_t vtd_sl_table_root_physical(const vtd_sl_table_t *table);
int vtd_allowing_context_build(const vtd_unit_profile_t *unit,
		uint16_t domain_id, uintptr_t root_physical,
		uint64_t *out_low, uint64_t *out_high);
