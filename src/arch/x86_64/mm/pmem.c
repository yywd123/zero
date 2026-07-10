#include <mm/pmem.h>
#include <mm/buddy.h>
#include <mm/vmem.h>

#include <utils/memutils.h>
#include <utils/math_helper.h>
#include <utils/list.h>

typedef struct {
	list_node_t node;

	uintptr_t start;
	uint64_t n4kpages_total;
} pmem_block_t;

static void process_usable_block(pmem_block_t *block, int *mmap_initialized,
																 size_t mmap_size) {
	//	x86需要忽略前1mb内存 使用可能会与保留区域冲突
	if(block->start < vmem_higher_half(0x100000)) {
		uint64_t skip_pages =
				(vmem_higher_half(0x100000) - block->start) >> MEM_4KSHIFT;
		if(skip_pages >= block->n4kpages_total) {
			block->n4kpages_total = 0;
		} else {
			block->n4kpages_total -= skip_pages;
			block->start = vmem_higher_half(0x100000);
		}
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
	pmem_block_t tmp_block;
	memset(&tmp_block, 0, sizeof(tmp_block));
	list_node_t block_list;
	int mmap_initialized = 0;
	size_t mmap_size =
			math_roundup(g_pages_nr_entries * sizeof(page_t), 0x1000) >> MEM_4KSHIFT;

	list_init(&block_list);

	for(size_t i = 0; i < nentries; i++) {
		efi_memory_descriptor_t *entry =
				ptr_index(efi_memory_descriptor_t *, mmap, desc_size, i);

		switch(entry->type) {
			case EfiConventionalMemory:
			case EfiBootServicesCode:
			case EfiBootServicesData:
				if(!tmp_block.start) tmp_block.start = entry->virtual_start;

				tmp_block.n4kpages_total += entry->number_of_pages;
				break;
			default:
				if(!tmp_block.start) break;

				process_usable_block(&tmp_block, &mmap_initialized, mmap_size);

				pmem_block_t *new_block =
						(pmem_block_t *)__builtin_alloca(sizeof(pmem_block_t));
				*new_block = tmp_block;
				list_prepend(&block_list, &new_block->node);

				tmp_block.start = 0;
				tmp_block.n4kpages_total = 0;
		}
	}

	if(tmp_block.start) {
		process_usable_block(&tmp_block, &mmap_initialized, mmap_size);

		pmem_block_t *new_block =
				(pmem_block_t *)__builtin_alloca(sizeof(pmem_block_t));
		*new_block = tmp_block;
		list_prepend(&block_list, &new_block->node);
	}

	pmem_block_t *entry = NULL;
	list_for_each_entry(entry, &block_list, node) {
		buddy_add_region(entry->start, entry->n4kpages_total);
	}
}