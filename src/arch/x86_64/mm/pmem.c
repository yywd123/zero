#include <mm/pmem.h>
#include <mm/buddy.h>
#include <mm/vmem.h>

#include <utils/debug.h>
#include <utils/math_helper.h>
#include <utils/memutils.h>

#define X86_LOW_MEMORY_LIMIT 0x100000

static bool usable_range(efi_memory_descriptor_t *entry, uintptr_t *start,
	uint64_t *pages) {
	if(!pmem_is_efi_memory_usable(entry->type) || entry->number_of_pages == 0)
		return false;

	/*
	 * VirtualStart belongs exclusively to UEFI runtime descriptors.  Ordinary
	 * usable RAM is reached through Zero's own higher-half direct map.
	 */
	*start = vmem_higher_half(entry->physical_start);
	*pages = entry->number_of_pages;
	uintptr_t low_memory_limit = vmem_higher_half(X86_LOW_MEMORY_LIMIT);
	if(*start < low_memory_limit) {
		uint64_t skip_pages = (low_memory_limit - *start) >> MEM_4KSHIFT;
		if(skip_pages >= *pages) return false;
		*start = low_memory_limit;
		*pages -= skip_pages;
	}
	return true;
}

void pmem_do_arch_init(efi_memory_descriptor_t *mmap, size_t desc_size,
								 size_t nentries) {
	uint64_t metadata_pages =
		math_roundup(g_pages_nr_entries * sizeof(page_t), MEM_4K) >> MEM_4KSHIFT;
	if(metadata_pages == 0) panic("pmem: empty physical memory map");

	uintptr_t metadata_start = 0;
	for(size_t i = 0; i < nentries; ++i) {
		efi_memory_descriptor_t *entry =
			ptr_index(efi_memory_descriptor_t *, mmap, desc_size, i);
		uintptr_t start;
		uint64_t pages;
		if(!usable_range(entry, &start, &pages) || pages < metadata_pages)
			continue;

		metadata_start = start;
		pmem_init_mmap(metadata_start);
		break;
	}

	if(!metadata_start)
		panic("pmem: no usable range can hold page metadata (%lu pages)",
			metadata_pages);

	uintptr_t metadata_end = metadata_start + (metadata_pages << MEM_4KSHIFT);
	for(size_t i = 0; i < nentries; ++i) {
		efi_memory_descriptor_t *entry =
			ptr_index(efi_memory_descriptor_t *, mmap, desc_size, i);
		uintptr_t start;
		uint64_t pages;
		if(!usable_range(entry, &start, &pages)) continue;

		uintptr_t end = start + (pages << MEM_4KSHIFT);
		if(end <= metadata_start || start >= metadata_end) {
			buddy_add_region(start, pages);
			continue;
		}

		if(start < metadata_start)
			buddy_add_region(start, (metadata_start - start) >> MEM_4KSHIFT);
		if(end > metadata_end)
			buddy_add_region(metadata_end, (end - metadata_end) >> MEM_4KSHIFT);
	}
}
