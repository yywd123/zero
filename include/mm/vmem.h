#pragma once

#include <mm/pmem.h>
#include <kernel/machine_conf.h>

#define vmem_higher_half(paddr) ((uintptr_t)(paddr) | g_machine_conf.vmem_higher_half_mask)
#define vmem_higher_half_ptr(p) ((typeof(p))vmem_higher_half(p))
#define vmem_higher_half_from_pfn(pfn)                                         \
	vmem_higher_half(pmem_paddr_from_pfn(pfn))
#define vmem_higher_half_from_page(page)                                       \
	vmem_higher_half(pmem_paddr_from_page(page))

#define vmem_higher_half_pfn(vaddr)                                            \
	(((uintptr_t)(vaddr) & ~g_machine_conf.vmem_higher_half_mask) >> MEM_4KSHIFT)
#define vmem_higher_half_to_page(vaddr)                                        \
	pmem_pfn_to_page(vmem_higher_half_pfn(vaddr))

#define vmem_strip_mask(vaddr) ((uintptr_t)(vaddr) & ~g_machine_conf.vmem_higher_half_mask)
