#include <stdint.h>
#include <string.h>

#include <mm/pmem.h>
#include <mm/vmem.h>

#include "test.h"

bool pmem_test(void) {
	efi_memory_descriptor_t runtime_map[] = {
		{
			.type = EfiConventionalMemory,
			.physical_start = 0x4000,
			.virtual_start = UINT64_MAX,
			.number_of_pages = 2,
		},
		{
			.type = EfiRuntimeServicesData,
			.physical_start = 0x1000,
			.virtual_start = UINT64_MAX,
			.number_of_pages = 1,
			.attribute = EFI_MEMORY_RUNTIME,
		},
	};
	size_t runtime_bad_index = SIZE_MAX;
	TEST_CHECK(pmem_prepare_efi_runtime_map(runtime_map,
		sizeof(runtime_map[0]), TEST_ARRAY_SIZE(runtime_map), 48,
		512ULL * MEM_1G, &runtime_bad_index) == 0);
	/* The helper must not reorder the map consumed by firmware. */
	TEST_CHECK(runtime_map[0].physical_start == 0x4000);
	TEST_CHECK(runtime_map[0].virtual_start == 0);
	TEST_CHECK(runtime_map[1].physical_start == 0x1000);
	TEST_CHECK(runtime_map[1].virtual_start == vmem_higher_half(0x1000));

	efi_memory_descriptor_t outside_direct_map = {
		.type = EfiConventionalMemory,
		.physical_start = MEM_1G,
		.number_of_pages = 1,
	};
	TEST_CHECK(pmem_prepare_efi_runtime_map(&outside_direct_map,
		sizeof(outside_direct_map), 1, 48, MEM_1G,
		&runtime_bad_index) == -ERANGE && runtime_bad_index == 0);
	outside_direct_map.type = EfiRuntimeServicesCode;
	outside_direct_map.attribute = EFI_MEMORY_RUNTIME;
	TEST_CHECK(pmem_prepare_efi_runtime_map(&outside_direct_map,
		sizeof(outside_direct_map), 1, 48, MEM_1G,
		NULL) == -ERANGE);

	efi_memory_descriptor_t valid[] = {
		{ .physical_start = 0x1000, .number_of_pages = 3 },
		{ .physical_start = 0x4000, .number_of_pages = 4 },
		{ .physical_start = 0x100000000ULL, .number_of_pages = 1 },
	};
	size_t bad_index = SIZE_MAX;
	TEST_CHECK(pmem_validate_efi_mmap(valid, sizeof(valid[0]),
		TEST_ARRAY_SIZE(valid), 48, &bad_index) == 0);

	efi_memory_descriptor_t invalid[2] = {
		{ .physical_start = 0x1000, .number_of_pages = 3 },
		{ .physical_start = 0x3000, .number_of_pages = 1 },
	};
	TEST_CHECK(pmem_validate_efi_mmap(invalid, sizeof(invalid[0]), 2, 48,
		&bad_index) == -EINVAL && bad_index == 1);

	invalid[1].physical_start = 0x4001;
	TEST_CHECK(pmem_validate_efi_mmap(invalid, sizeof(invalid[0]), 2, 48,
		&bad_index) == -EINVAL && bad_index == 1);

	invalid[1].physical_start = 1ULL << 48;
	TEST_CHECK(pmem_validate_efi_mmap(invalid, sizeof(invalid[0]), 2, 48,
		&bad_index) == -EINVAL && bad_index == 1);

	invalid[1].physical_start = (1ULL << 48) - MEM_4K;
	invalid[1].number_of_pages = 2;
	TEST_CHECK(pmem_validate_efi_mmap(invalid, sizeof(invalid[0]), 2, 48,
		&bad_index) == -EOVERFLOW && bad_index == 1);

	invalid[1].physical_start = 0x4000;
	invalid[1].number_of_pages = (UINT64_MAX >> MEM_4KSHIFT) + 1;
	TEST_CHECK(pmem_validate_efi_mmap(invalid, sizeof(invalid[0]), 2, 48,
		&bad_index) == -EOVERFLOW && bad_index == 1);

	TEST_CHECK(pmem_validate_efi_mmap(valid,
		offsetof(efi_memory_descriptor_t, reserved) - 1,
		TEST_ARRAY_SIZE(valid), 48, NULL) == -EINVAL);
	TEST_CHECK(pmem_validate_efi_mmap(valid, sizeof(valid[0]),
		SIZE_MAX / sizeof(valid[0]) + 1, 48, NULL) == -EINVAL);
	return true;
}
