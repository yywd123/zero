#pragma once

#include <mm/pmem.h>

#define VADDR_HIGHER_HALF_MASK (0xffff800000000000)

#define vmem_higher_half(paddr) ((uintptr_t)(paddr) | VADDR_HIGHER_HALF_MASK)
#define vmem_higher_half_ptr(p) ((typeof(p))vmem_higher_half(p))
#define vmem_higher_half_from_pfn(pfn)                                         \
	vmem_higher_half(pmem_paddr_from_pfn(pfn))
#define vmem_higher_half_from_page(page)                                       \
	vmem_higher_half(pmem_paddr_from_page(page))

#define vmem_higher_half_pfn(vaddr)                                            \
	(((uintptr_t)(vaddr) & ~VADDR_HIGHER_HALF_MASK) >> MEM_4KSHIFT)
#define vmem_higher_half_to_page(vaddr)                                        \
	pmem_pfn_to_page(vmem_higher_half_pfn(vaddr))
