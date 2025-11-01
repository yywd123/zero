#include <mm/pmem.h>
#include <mm/buddy.h>
#include <mm/vmem.h>

#include <drv/serial.h>

#include <utils/memutils.h>
#include <utils/math_helper.h>
#include <utils/list.h>

typedef struct {
	list_node_t node;

	uintptr_t start;
	uint64_t n4kpages_total;
	uint64_t n4kpages_free;
} pmem_block_t;

static void process_usable_block(pmem_block_t *block, int *mmap_initialized,
																 size_t mmap_size) {
	//	x86需要忽略前1mb内存 使用可能会与保留区域冲突
	if(block->start < vmem_higher_half(0x100000)) {
		block->n4kpages_total -=
				(vmem_higher_half(0x100000) - block->start) >> MEM_4KSHIFT;
		block->start = vmem_higher_half(0x100000);
	}

	//	找到足够大小的块存放页元数据
	if(!(*mmap_initialized) && block->n4kpages_total >= mmap_size) {
		pmem_init_mmap(block->start);
		block->start += mmap_size << MEM_4KSHIFT;
		block->n4kpages_total -= mmap_size;
		*mmap_initialized = 1;
	}
}

void pmem_do_arch_init(efi_memory_descriptor_t *mmap, size_t desc_size,
											 size_t nentries) {
	pmem_block_t block = {0};
	list_node_t block_list = {0};
	int mmap_initialized = 0;
	size_t mmap_size =
			math_roundup(__mem_map_nentries * sizeof(page_t), 0x1000) >> MEM_4KSHIFT;

	for(size_t i = 0; i < nentries; i++) {
		efi_memory_descriptor_t *entry =
				ptr_index(efi_memory_descriptor_t *, mmap, desc_size, i);

		switch(entry->type) {
			case EfiConventionalMemory:
			case EfiBootServicesCode:
			case EfiBootServicesData:
				if(!block.start) block.start = entry->virtual_start;

				block.n4kpages_total += entry->number_of_pages;
				break;
			default:
				if(!block.start) break;

				process_usable_block(&block, &mmap_initialized, mmap_size);

				pmem_block_t *new_block =
						(pmem_block_t *)__builtin_alloca(sizeof(pmem_block_t));
				*new_block = block;
				list_prepend(&block_list, &new_block->node);

				block.start = 0;
				block.n4kpages_total = 0;
		}
	}

	if(block.start) {
		process_usable_block(&block, &mmap_initialized, mmap_size);

		pmem_block_t *new_block =
				(pmem_block_t *)__builtin_alloca(sizeof(pmem_block_t));
		*new_block = block;
		list_prepend(&block_list, &new_block->node);
	}

	pmem_block_t *b = (pmem_block_t *)&block_list;
	while((b = (pmem_block_t *)list_next_node(&b->node)) != NULL) {
		buddy_add_region(b->start, b->n4kpages_total);
	}
}