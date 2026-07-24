#pragma once

#include <efi/efi.h>

#include <utils/list.h>

#ifndef NDEBUG
size_t __pmem_validate_pfn(size_t pfn);
#define pmem_validate_pfn(pfn) __pmem_validate_pfn(pfn)
#else
#define pmem_validate_pfn(pfn) (pfn)
#endif

#define PMEM_NBLOCKS (64)

#define PG_USED BIT(0)
#define PG_SLUB BIT(1)
#define PG_BUDDY BIT(2)
#define PG_PAGETABLE BIT(3)
/* 仅 block head 设置；buddy_free 的单次所有权凭据。 */
#define PG_BUDDY_ALLOCATED BIT(4)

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

#define pmem_page_to_pfn(page) (pmem_validate_pfn((size_t)((page) - g_pages)))
#define pmem_pfn_to_page(pfn) (&g_pages[pmem_validate_pfn(pfn)])
#define pmem_paddr_from_pfn(pfn) ((pfn) << MEM_4KSHIFT)
#define pmem_paddr_from_page(page) (pmem_paddr_from_pfn(pmem_page_to_pfn(page)))

void pmem_init(void);
void pmem_init_mmap(uintptr_t addr);

/*
 * 校验已经按 physical_start 升序排列的 EFI memory map。
 * descriptor 必须页对齐、互不重叠，且完整范围落在 physical_address_bits 内。
 * 失败时 bad_index（若非 NULL）指出首个无效 descriptor。
 */
int pmem_validate_efi_mmap(const void *mmap, size_t desc_size, size_t nentries,
	uint8_t physical_address_bits, size_t *bad_index);

/*
 * Preserve firmware descriptor order for SetVirtualAddressMap, zero every
 * non-runtime VirtualStart and translate only EFI_MEMORY_RUNTIME ranges.
 * Usable RAM and runtime ranges must fit the bootstrap direct-map window.
 */
int pmem_prepare_efi_runtime_map(void *mmap, size_t desc_size, size_t nentries,
	uint8_t physical_address_bits, uintptr_t direct_map_limit,
	size_t *bad_index);

void pmem_do_arch_init(efi_memory_descriptor_t *mmap, size_t desc_size,
											 size_t nentries);

static inline bool pmem_is_efi_memory_usable(uint32_t type) {
	switch(type) {
		case EfiConventionalMemory:
		case EfiBootServicesCode:
		case EfiBootServicesData:
			return true;
		default: return false;
	}
}

#include_next <mm/pmem.h>
