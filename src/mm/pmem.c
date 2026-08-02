/*
 * pmem -- 物理内存元数据管理
 *
 * 职责: 从 UEFI 内存映射表发现可用物理内存,建立 page_t 元数据数组,
 *       将可用区域注册到 buddy allocator,并设置 higher-half 虚拟地址映射
 *
 * 调用时机: kernel_main() 初始化阶段,在 buddy_init() 之后、kmalloc_init() 之前
 * 关键状态: g_pages / g_pages_nr_entries 建立后不可缩减
 *
 * 详见 doc/learning/memory-layers.md
 */
#include <mm/pmem.h>
#include <mm/vmem.h>
#include <mm/buddy.h>

#include <kernel/machine_conf.h>
#include <kernel/log.h>
#include <kernel/paging.h>
#include <kernel/physical_resource_registry.h>

#include <utils/sort.h>
#include <utils/memutils.h>
#include <utils/debug.h>
#include <utils/math_helper.h>

#define EFI_MEMORY_MAP_MAX_SIZE (16 * MEM_1M)
#define EFI_MEMORY_MAP_SLACK_DESCRIPTORS 8
#define EFI_MEMORY_MAP_MAX_RETRIES 16
#define EFI_MEMORY_DESCRIPTOR_MIN_SIZE offsetof(efi_memory_descriptor_t, reserved)

size_t g_pages_nr_entries = 0;
page_t *g_pages = NULL;

#ifndef NDEBUG
size_t __pmem_validate_pfn(size_t pfn) {
	if(pfn >= g_pages_nr_entries) {
		panic("pfn(%ld) exceeded __mem_map_nentries(%ld)", pfn, g_pages_nr_entries);
	}

	return pfn;
}
#endif

static bool pmem_efi_mmap_cmp_gt(const void *p1, const void *p2) {
	efi_memory_descriptor_t *d1 = (efi_memory_descriptor_t *)p1;
	efi_memory_descriptor_t *d2 = (efi_memory_descriptor_t *)p2;

	return d1->physical_start > d2->physical_start;
}

int pmem_validate_efi_mmap(const void *mmap, size_t desc_size, size_t nentries,
		uint8_t physical_address_bits, size_t *bad_index) {
	if(bad_index) *bad_index = 0;
	if(!mmap || nentries == 0
			|| desc_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE
			|| desc_size > SIZE_MAX / nentries
			|| physical_address_bits < 32 || physical_address_bits > 52)
		return -EINVAL;

	uint64_t physical_limit = 1ULL << physical_address_bits;
	uint64_t previous_end = 0;
	bool have_previous_range = false;

	for(size_t i = 0; i < nentries; i++) {
		efi_memory_descriptor_t descriptor = {0};
		memcpy(&descriptor, (const uint8_t *)mmap + i * desc_size,
			EFI_MEMORY_DESCRIPTOR_MIN_SIZE);
		if(bad_index) *bad_index = i;

		if((descriptor.physical_start & MEM_4KMASK) != 0
				|| descriptor.physical_start >= physical_limit)
			return -EINVAL;
		if(descriptor.number_of_pages > (UINT64_MAX >> MEM_4KSHIFT))
			return -EOVERFLOW;

		uint64_t length = descriptor.number_of_pages << MEM_4KSHIFT;
		if(length > physical_limit - descriptor.physical_start)
			return -EOVERFLOW;
		if(length == 0) continue;

		uint64_t end = descriptor.physical_start + length;
		if(have_previous_range && descriptor.physical_start < previous_end)
			return -EINVAL;
		previous_end = end;
		have_previous_range = true;
	}

	return 0;
}

int pmem_prepare_efi_runtime_map(void *mmap, size_t desc_size, size_t nentries,
		uint8_t physical_address_bits, uintptr_t direct_map_limit,
		size_t *bad_index) {
	if(bad_index) *bad_index = 0;
	if(!mmap || nentries == 0
			|| desc_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE
			|| desc_size > SIZE_MAX / nentries
			|| physical_address_bits < 32 || physical_address_bits > 52
			|| direct_map_limit == 0)
		return -EINVAL;

	uint64_t physical_limit = 1ULL << physical_address_bits;
	for(size_t i = 0; i < nentries; i++) {
		uint8_t *raw = (uint8_t *)mmap + i * desc_size;
		efi_memory_descriptor_t descriptor = {0};
		memcpy(&descriptor, raw, EFI_MEMORY_DESCRIPTOR_MIN_SIZE);
		if(bad_index) *bad_index = i;

		if((descriptor.physical_start & MEM_4KMASK) != 0
				|| descriptor.physical_start >= physical_limit)
			return -EINVAL;
		if(descriptor.number_of_pages > (UINT64_MAX >> MEM_4KSHIFT))
			return -EOVERFLOW;
		uint64_t length = descriptor.number_of_pages << MEM_4KSHIFT;
		if(length > physical_limit - descriptor.physical_start)
			return -EOVERFLOW;
		uint64_t end = descriptor.physical_start + length;
		bool needs_direct_map = pmem_is_efi_memory_usable(descriptor.type)
			|| (descriptor.attribute & EFI_MEMORY_RUNTIME) != 0;
		if(needs_direct_map && (length == 0
				|| descriptor.physical_start >= direct_map_limit
				|| end > direct_map_limit))
			return -ERANGE;

		uint64_t virtual_start = 0;
		if(descriptor.attribute & EFI_MEMORY_RUNTIME)
			virtual_start = vmem_higher_half(descriptor.physical_start);
		memcpy(raw + offsetof(efi_memory_descriptor_t, virtual_start),
			&virtual_start, sizeof(virtual_start));
	}
	return 0;
}

void pmem_init() {
	efi_handle_t image_handle = g_efi_image_handle;
	efi_system_table_t *system_table = g_efi_system_table;
	efi_boot_services_t *bs = system_table->boot_services;
	efi_runtime_services_t *rt = system_table->runtime_services;

	USING(bs->get_memory_map, get_memory_map);
	USING(bs->allocate_pool, allocate_pool);
	USING(bs->free_pool, free_pool);
	USING(bs->exit_boot_services, exit_boot_services);
	USING(rt->set_virtual_address_map, set_virtual_address_map);

	efi_status_t status = 0;

	size_t map_size = 0;
	uint64_t map_key = 0;
	size_t desc_size = 0;
	uint32_t desc_ver = 0;
	efi_memory_descriptor_t *mmap = NULL;

	if((status = get_memory_map(&map_size, NULL, &map_key, &desc_size, &desc_ver))
		 != EFI_BUFFER_TOO_SMALL) {
		panic("Failed to get size of memory map: 0x%016lx", status);
	}
	if(map_size == 0 || desc_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE
			|| map_size > EFI_MEMORY_MAP_MAX_SIZE
			|| desc_size > (EFI_MEMORY_MAP_MAX_SIZE - map_size)
				/ EFI_MEMORY_MAP_SLACK_DESCRIPTORS)
		panic("Invalid EFI memory map dimensions: size=%zu desc=%zu",
			map_size, desc_size);

	size_t mmap_capacity = map_size
		+ desc_size * EFI_MEMORY_MAP_SLACK_DESCRIPTORS;
	if((status = allocate_pool(EfiLoaderData, mmap_capacity, (void **)&mmap))
			!= EFI_SUCCESS)
		panic("Failed to allocate EFI memory map buffer: 0x%016lx size=%zu",
			status, mmap_capacity);

	bool exited_boot_services = false;
	for(uint32_t attempt = 0; attempt < EFI_MEMORY_MAP_MAX_RETRIES; attempt++) {
		map_size = mmap_capacity;
		status = get_memory_map(&map_size, mmap, &map_key, &desc_size, &desc_ver);
		if(status == EFI_BUFFER_TOO_SMALL) {
			if(map_size == 0 || desc_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE
					|| map_size > EFI_MEMORY_MAP_MAX_SIZE
					|| desc_size > (EFI_MEMORY_MAP_MAX_SIZE - map_size)
						/ EFI_MEMORY_MAP_SLACK_DESCRIPTORS)
				panic("EFI memory map grew beyond bounds: size=%zu desc=%zu",
					map_size, desc_size);

			size_t new_capacity = map_size
				+ desc_size * EFI_MEMORY_MAP_SLACK_DESCRIPTORS;
			if((status = free_pool(mmap)) != EFI_SUCCESS)
				panic("Failed to release EFI memory map buffer: 0x%016lx", status);
			if((status = allocate_pool(EfiLoaderData, new_capacity,
					(void **)&mmap)) != EFI_SUCCESS)
				panic("Failed to grow EFI memory map buffer: 0x%016lx size=%zu",
					status, new_capacity);
			mmap_capacity = new_capacity;
			continue;
		}
		if(status != EFI_SUCCESS)
			panic("Failed to get memory map: 0x%016lx(mmap=%p, size=%zu)",
				status, mmap, map_size);
		if(desc_size < EFI_MEMORY_DESCRIPTOR_MIN_SIZE || desc_size == 0
				|| map_size == 0 || map_size > mmap_capacity
				|| map_size % desc_size != 0)
			panic("Invalid EFI memory map layout: size=%zu desc=%zu capacity=%zu",
				map_size, desc_size, mmap_capacity);

		status = exit_boot_services(image_handle, map_key);
		if(status == EFI_SUCCESS) {
			exited_boot_services = true;
			break;
		}
		if(status != EFI_INVALID_PARAMETER)
			panic("Failed to exit boot services: 0x%016lx", status);
	}
	if(!exited_boot_services)
		panic("EFI memory map did not stabilize before ExitBootServices");

	size_t nentries = map_size / desc_size;
	uintptr_t maxaddr = 0;
	size_t bad_index = 0;
	int validation = pmem_prepare_efi_runtime_map(mmap, desc_size, nentries,
		g_machine_conf.physical_address_bits, g_direct_map_phys_limit,
		&bad_index);
	if(validation != 0)
		panic("Invalid EFI runtime descriptor[%zu]: error=%d", bad_index,
			validation);

	/* Firmware requires the GetMemoryMap descriptor order to remain intact. */
	if((status = set_virtual_address_map(map_size, desc_size, desc_ver, mmap))
		 != EFI_SUCCESS)
		panic("Failed to SetVirtualAddressMap(): 0x%016lx", status);

	sort(mmap, nentries, desc_size, false, pmem_efi_mmap_cmp_gt);
	validation = pmem_validate_efi_mmap(mmap, desc_size, nentries,
		g_machine_conf.physical_address_bits, &bad_index);
	if(validation != 0)
		panic("Invalid EFI memory descriptor[%zu]: error=%d", bad_index,
			validation);
	int direct_map_protect = physical_resource_registry_protect(0,
		g_direct_map_phys_limit, PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS);
	if(direct_map_protect != 0)
		panic("physical registry: direct-map alias protection failed "
			"length=0x%lx error=%d", g_direct_map_phys_limit,
			direct_map_protect);

	for(size_t i = 0; i < nentries; i++) {
		efi_memory_descriptor_t *desc =
				ptr_index(efi_memory_descriptor_t *, mmap, desc_size, i);

		if(desc->physical_start > UINTPTR_MAX
				|| desc->number_of_pages > (UINTPTR_MAX >> MEM_4KSHIFT))
			panic("EFI memory descriptor address overflow: base=0x%lx pages=%lu",
				desc->physical_start, desc->number_of_pages);
		uintptr_t length = (uintptr_t)desc->number_of_pages << MEM_4KSHIFT;
		if((uintptr_t)desc->physical_start > UINTPTR_MAX - length)
			panic("EFI memory descriptor end overflow: base=0x%lx length=0x%lx",
				desc->physical_start, length);

		uintptr_t end = (uintptr_t)desc->physical_start + length;
		if(pmem_is_efi_memory_usable((desc->type)) && end > maxaddr) maxaddr = end;
		bool runtime_mmio = desc->type == EfiMemoryMappedIO
			&& (desc->attribute & EFI_MEMORY_RUNTIME) != 0;
		if(length != 0 && desc->type != EfiMemoryMappedIOPortSpace
				&& (desc->type != EfiMemoryMappedIO || runtime_mmio)) {
			uint32_t kinds = PHYSICAL_RESOURCE_PROTECTED_FIRMWARE;
			if(pmem_is_efi_memory_usable(desc->type))
				kinds = PHYSICAL_RESOURCE_PROTECTED_RAM
					| PHYSICAL_RESOURCE_PROTECTED_BUDDY;
			if(desc->type == EfiLoaderCode || desc->type == EfiLoaderData)
				kinds |= PHYSICAL_RESOURCE_PROTECTED_KERNEL;
			int protect = physical_resource_registry_protect(
				desc->physical_start, length, kinds);
			if(protect != 0)
				panic("physical registry: EFI protection publication failed "
					"base=0x%lx length=0x%lx type=%u error=%d",
					desc->physical_start, length, desc->type, protect);
		}
	}

	g_pages_nr_entries = maxaddr >> MEM_4KSHIFT;

	pmem_do_arch_init(mmap, desc_size, nentries);
	buddy_zone_init();
}

void pmem_init_mmap(uintptr_t addr) {
	assert(g_pages == NULL);

	g_pages = (page_t *)addr;
	memset(g_pages, 0, g_pages_nr_entries * sizeof(page_t));

	debug_msg("pmem: mmap ready: %p@%ld pages(size %ld pages)\n",
						g_pages,
						g_pages_nr_entries,
						math_roundup(g_pages_nr_entries * sizeof(page_t), 0x1000)
								>> MEM_4KSHIFT);
}
