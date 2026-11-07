#pragma once

#include <boot/environment.h>

#include <utils/list.h>

#ifndef NDEBUG
size_t __pmem_validate_pfn(size_t pfn);
#define pmem_validate_pfn(pfn) __pmem_validate_pfn(pfn)
#else
#define pmem_validate_pfn(pfn) (pfn)
#endif


#define PG_USED BIT(0)
#define PG_SLUB BIT(1)
#define PG_BUDDY BIT(2)
#define PG_PAGETABLE BIT(3)
/* 仅 block head 设置；buddy_free 的单次所有权凭据。 */
#define PG_BUDDY_ALLOCATED BIT(4)
/* memory_object 的数据页（含高阶 block 的 tail page）；不是 block ownership。 */
#define PG_MEMORY_OBJECT BIT(5)

typedef struct page {
	uint32_t flags;
	/*
	 * union 的解释由用途 flags 决定：PG_SLUB 只允许访问 slub_priv，PG_BUDDY
	 * 只允许访问 buddy_priv。PG_BUDDY_ALLOCATED 是正交的 block ownership，
	 * 不会让两个 union member 同时有效。
	 */
	union {
		struct {
			list_node_t node;
			struct slub_cache_t *cache;
			struct page *slub_page;
			list_node_t *freelist;
			uint16_t freeobjs;
			uint16_t objects;
			uint16_t object_offset;
			uint8_t order;
		} slub_priv;

		struct {
			list_node_t node;
			uint8_t order;
			uint8_t zone;
		} buddy_priv;
	};
} page_t;

static_assert(sizeof(page_t) <= 64, "page_t too large");

extern uint64_t g_pages_nr_entries;
extern page_t *g_pages;

typedef struct pmem_withheld_range {
	uintptr_t physical_start;
	uint64_t page_count;
} pmem_withheld_range_t;

/* 启动期 firmware 内存账本；只记录 ACPI reclaim/NVS，不表示 device authority。 */
#define PMEM_FIRMWARE_REGION_CAPACITY 64U
typedef struct pmem_firmware_region {
	uintptr_t physical_start;
	uint64_t page_count;
	boot_memory_firmware_class_t firmware_class;
} pmem_firmware_region_t;

typedef int (*pmem_withheld_range_callback_t)(void *callback_private,
		const pmem_withheld_range_t *range);

#define pmem_page_to_pfn(page) (pmem_validate_pfn((size_t)((page) - g_pages)))
#define pmem_pfn_to_page(pfn) (&g_pages[pmem_validate_pfn(pfn)])
#define pmem_paddr_from_pfn(pfn) ((pfn) << MEM_4KSHIFT)
#define pmem_paddr_from_page(page) (pmem_paddr_from_pfn(pmem_page_to_pfn(page)))

void pmem_init(void);
void pmem_init_mmap(uintptr_t metadata_alias);

int pmem_do_arch_init(const boot_memory_query_ops_t *queries,
	boot_query_scope_t *scope);
int pmem_for_each_withheld_range(pmem_withheld_range_callback_t callback,
	void *callback_private);
int pmem_close_withheld_iteration(void);
int pmem_publish_withheld_memory(void);
size_t pmem_withheld_range_count(void);
size_t pmem_firmware_region_count(void);
const pmem_firmware_region_t *pmem_firmware_region_at(size_t index);
bool pmem_firmware_ledger_complete(void);

#ifdef ZERO_HOST_TEST
void pmem_test_reset_withheld(void);
int pmem_test_add_withheld(uintptr_t physical_start, uint64_t page_count);
#endif

#include_next <mm/pmem.h>
