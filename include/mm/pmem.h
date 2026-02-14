#pragma once

#include <efi/efi.h>

#include <utils/list.h>

#ifndef NDEBUG
size_t __pmem_validate_pfn(size_t pfn);
#define pmem_validate_pfn(pfn) __pmem_validate_pfn(pfn)
#else
#define pmem_validate_pfn(pfn) (pfn)
#endif

#define MEM_4K (0x1000)
#define MEM_4KSHIFT (12)
#define MEM_4KMASK (MEM_4K - 1)

#define PMEM_NBLOCKS (64)

#define PG_USED BIT(0)
#define PG_SLUB BIT(1)
#define PG_BUDDY BIT(2)

typedef struct {
	uint32_t flags;
	union {
		struct {
			list_node_t node;
			list_node_t obj_list;
			uint16_t freeobjs;
		} slub_priv;

		struct {
			uint8_t order;
			uint8_t zone;
			list_node_t node;
		} buddy_priv;
	};
} page_t;

extern uint64_t __mem_map_nentries;
extern page_t *__mem_map;

#define pmem_page_to_pfn(page) (pmem_validate_pfn((size_t)((page) - __mem_map)))
#define pmem_pfn_to_page(pfn) (&__mem_map[pmem_validate_pfn(pfn)])
#define pmem_paddr_from_pfn(pfn) ((pfn) << MEM_4KSHIFT)
#define pmem_paddr_from_page(page) (pmem_paddr_from_pfn(pmem_page_to_pfn(page)))

void pmem_init();
void pmem_init_mmap(uintptr_t addr);

void pmem_do_arch_init(efi_memory_descriptor_t *mmap, size_t desc_size,
											 size_t nentries);

#include_next <mm/pmem.h>