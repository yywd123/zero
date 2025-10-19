#include <mm/pmem.h>
#include <mm/buddy.h>

#include <drv/serial.h>

#include <utils/math_helper.h>

typedef struct {
	uintptr_t start;
	uint64_t n4kpages_total;
	uint64_t n4kpages_free;
} pmem_block_t;

static void process_usable_block(pmem_block_t *block, int *mmap_ok,
																 size_t mmap_size) {
	//	x86需要忽略前1mb内存 使用可能会与保留区域冲突
	if(block->start < 0x100000) {
		block->n4kpages_total -= (0x100000 - block->start) >> MEM_4KSHIFT;
		block->start = 0x100000;
	}

	//	找到足够大小的块存放页元数据
	if(!(*mmap_ok) && block->n4kpages_total >= mmap_size) {
		pmem_init_mmap(block->start);
		block->start += mmap_size << MEM_4KSHIFT;
		block->n4kpages_total -= mmap_size;
		*mmap_ok = 1;

		return;
	}

	if(*mmap_ok) buddy_add_region(block->start, block->n4kpages_total);
}

void pmem_do_arch_init(efi_memory_descriptor_t *mmap, size_t nentries) {
	pmem_block_t block = {0};
	int mmap_ok = 0;
	size_t mmap_size =
			math_roundup(__mem_map_nentries * sizeof(page_t), 0x1000) >> MEM_4KSHIFT;

	for(size_t i = 0; i < nentries; i++) {
		efi_memory_descriptor_t *entry = &mmap[i];

		switch(entry->type) {
			case EfiConventionalMemory:
			case EfiBootServicesCode:
			case EfiBootServicesData:
				if(!block.start) block.start = entry->physical_start;

				block.n4kpages_total += entry->number_of_pages;
				break;
			default:
				if(!block.start) break;

				process_usable_block(&block, &mmap_ok, mmap_size);

				block.start = 0;
				block.n4kpages_total = 0;

				if(mmap_ok == 1) {
					i = 0;
					mmap_ok = 2;
				}
		}
	}

	if(block.start) process_usable_block(&block, &mmap_ok, mmap_size);
}