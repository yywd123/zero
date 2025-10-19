#pragma once

#include <mm/pmem.h>

#define VIRT_OFFSET (0xffff800000000000)

#define vmem_virt_to_phys(vaddr) ((uintptr_t)(vaddr) - VIRT_OFFSET)
#define vmem_phys_to_virt(paddr) ((uintptr_t)(paddr) + VIRT_OFFSET)

#define vmem_virt_to_page(vaddr)                                               \
	pmem_pfn_to_page(vmem_virt_to_phys(vaddr) >> MEM_4KSHIFT)
