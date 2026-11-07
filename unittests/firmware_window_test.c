#include <stdint.h>
#include <stdio.h>

#include <kernel/address_space.h>
#include <kernel/firmware_window.h>
#include <mm/firmware_memory.h>

#include "test.h"

static bool test_window_validation(void) {
	firmware_memory_region_t regions[] = {
		{
			.physical_start = 0x1000,
			.page_count = 4,
			.firmware_class = BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM,
		},
		{
			.physical_start = 0x8000,
			.page_count = 2,
			.firmware_class = BOOT_MEMORY_FIRMWARE_ACPI_NVS,
		},
	};
	firmware_window_t *window = NULL;
	int create_ret = firmware_window_create_for_test(regions,
		TEST_ARRAY_SIZE(regions), &window);
	if(create_ret != 0 || !window) {
		fprintf(stderr, "firmware window create ret=%d count=%zu\n",
			create_ret, (size_t)TEST_ARRAY_SIZE(regions));
		return false;
	}
	TEST_CHECK(firmware_window_region_count(window) == 2);
	TEST_CHECK(firmware_window_region_at(window, 0)->physical_start == 0x1000);
	TEST_CHECK(firmware_window_region_at(window, 2) == NULL);

	TEST_CHECK(firmware_window_validate_map(window, 0, 0, MEM_4K,
		0x40000000) == 0);
	TEST_CHECK(firmware_window_validate_map(window, 0, MEM_4K, 3 * MEM_4K,
		0x401000) == 0);
	TEST_CHECK(firmware_window_validate_map(window, 1, MEM_4K, MEM_4K,
		0x40000000) == 0);

	/* 越界、非页对齐、空长度、非法 region 都必须在 PTE 安装前拒绝。 */
	TEST_CHECK(firmware_window_validate_map(window, 0, 4 * MEM_4K, MEM_4K,
		0x40000000) == -ERANGE);
	TEST_CHECK(firmware_window_validate_map(window, 0, 0, 5 * MEM_4K,
		0x40000000) == -ERANGE);
	TEST_CHECK(firmware_window_validate_map(window, 0, 1, MEM_4K,
		0x40000000) == -EINVAL);
	TEST_CHECK(firmware_window_validate_map(window, 0, 0, 1,
		0x40000000) == -EINVAL);
	TEST_CHECK(firmware_window_validate_map(window, 0, 0, 0,
		0x40000000) == -EINVAL);
	TEST_CHECK(firmware_window_validate_map(window, 0, 0, MEM_4K,
		0x40000001) == -EINVAL);
	TEST_CHECK(firmware_window_validate_map(window, 2, 0, MEM_4K,
		0x40000000) == -EINVAL);
	TEST_CHECK(firmware_window_validate_map(window, 0, 0, MEM_4K,
		USER_VADDR_MIN - MEM_4K) == -ERANGE);
	TEST_CHECK(firmware_window_validate_map(window, 0, 0, 2 * MEM_4K,
		USER_VADDR_MAX - MEM_4K) == -ERANGE);

	TEST_CHECK(kobject_begin_close(&window->object) == 0);
	TEST_CHECK(firmware_window_validate_map(window, 0, 0, MEM_4K,
		0x40000000) == -EOBJCLOSED);
	kobject_put(&window->object);
	return true;
}

static bool test_window_from_empty_ledger(void) {
	firmware_memory_reset();
	firmware_window_t *window = NULL;
	TEST_CHECK(firmware_window_create_from_ledger(&window) == -ENODEV);
	TEST_CHECK(window == NULL);
	return true;
}

bool firmware_window_test(void) {
	return test_window_validation() && test_window_from_empty_ledger();
}
