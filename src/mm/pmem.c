#include <mm/pmem.h>
#include <mm/vmem.h>
#include <mm/buddy.h>

#include <drv/serial.h>

#include <utils/sort.h>
#include <utils/bitmap.h>
#include <utils/memutils.h>
#include <utils/debug.h>
#include <utils/math_helper.h>

size_t __mem_map_nentries = 0;
page_t *__mem_map = NULL;

#ifndef NDEBUG
size_t __pmem_validate_pfn(size_t pfn) {
	if(pfn >= __mem_map_nentries) {
		panic("pfn(%ld) exceeded __mem_map_nentries(%ld)", pfn, __mem_map_nentries);
	}

	return pfn;
}
#endif

static bool pmem_efi_mmap_cmp_gt(const void *p1, const void *p2) {
	efi_memory_descriptor_t *d1 = (efi_memory_descriptor_t *)p1;
	efi_memory_descriptor_t *d2 = (efi_memory_descriptor_t *)p2;

	return d1->physical_start > d2->physical_start;
}

static inline bool pmem_is_efi_memory_usable(uint32_t type) {
	switch(type) {
		case EfiConventionalMemory:
		case EfiBootServicesCode:
		case EfiBootServicesData:
		case EfiLoaderCode:
		case EfiLoaderData: return true;
		default: return false;
	}
}

void pmem_init() {
	efi_handle_t image_handle = efi_get_image_handle();
	efi_system_table_t *system_table = efi_acquire_system_table();
	efi_boot_services_t *bs = system_table->boot_services;
	efi_runtime_services_t *rt = system_table->runtime_services;
	efi_status_t status = 0;

	size_t map_size = 0;
	uint64_t map_key = 0;
	size_t desc_size = 0;
	uint32_t desc_ver = 0;
	efi_memory_descriptor_t *mmap = NULL;

	if((status =
					bs->get_memory_map(&map_size, NULL, &map_key, &desc_size, &desc_ver))
		 != EFI_BUFFER_TOO_SMALL) {
		panic("Failed to get size of memory map: 0x%016lx", status);
	}

	mmap = __builtin_alloca(map_size);

	if((status =
					bs->get_memory_map(&map_size, mmap, &map_key, &desc_size, &desc_ver))
		 != 0) {
		panic("Failed to get memory map: 0x%016lx(mmap=%p, size=%zu)", status, mmap,
					map_size);
	}

	if((status = bs->exit_boot_services(image_handle, map_key)) != 0) {
		panic("Failed to exit boot services: 0x%016lx", status);
	}

	size_t nentries = map_size / desc_size;
	uintptr_t maxaddr = 0;

	sort(mmap, nentries, desc_size, false, pmem_efi_mmap_cmp_gt);

	for(size_t i = 0; i < nentries; i++) {
		efi_memory_descriptor_t *desc =
				ptr_index(efi_memory_descriptor_t *, mmap, desc_size, i);

		desc->virtual_start = vmem_higher_half(desc->physical_start);

		uintptr_t end =
				desc->physical_start + (desc->number_of_pages << MEM_4KSHIFT);
		if(pmem_is_efi_memory_usable((desc->type)) && end > maxaddr) maxaddr = end;
	}

	if((status = rt->set_virtual_address_map(map_size, desc_size, desc_ver, mmap))
		 != 0) {
		panic("Failed to SetVirtualAddressMap()");
	}

	__mem_map_nentries = maxaddr >> MEM_4KSHIFT;

	pmem_do_arch_init(mmap, desc_size, nentries);
	buddy_zone_init();

	efi_release_system_table(system_table);
}

void pmem_init_mmap(uintptr_t addr) {
	assert(__mem_map == NULL);

	__mem_map = (page_t *)addr;
	memset(__mem_map, 0, __mem_map_nentries * sizeof(page_t));

	debug_msg("pmem: mmap ready: %p@%ld pages(size %ld pages)", __mem_map,
						__mem_map_nentries,
						math_roundup(__mem_map_nentries * sizeof(page_t), 0x1000)
								>> MEM_4KSHIFT);
}
