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

typedef struct page {
	uint32_t flags;
	union {
		struct {
			list_node_t node;
			struct slub_cache_t *cache;
			struct page *slub_page;
			list_node_t *freelist;
			uint16_t freeobjs;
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

void pmem_init();
void pmem_init_mmap(uintptr_t addr);

void pmem_do_arch_init(efi_memory_descriptor_t *mmap, size_t desc_size,
											 size_t nentries);

#include_next <mm/pmem.h>