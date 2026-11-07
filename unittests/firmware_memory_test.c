#include <stdint.h>

#include <mm/firmware_memory.h>

#include "test.h"

static boot_memory_entry_t region(uintptr_t start, uint64_t pages,
		boot_memory_firmware_class_t kind) {
	return (boot_memory_entry_t) {
		.physical_start = start,
		.page_count = pages,
		.kind = BOOT_MEMORY_RAM,
		.owner = BOOT_MEMORY_OWNER_PLATFORM,
		.firmware_class = kind,
	};
}

bool firmware_memory_test(void) {
	firmware_memory_reset();
	TEST_CHECK(firmware_memory_ledger_complete());
	TEST_CHECK(firmware_memory_region_count() == 0);
	TEST_CHECK(firmware_memory_region_at(0) == NULL);

	boot_memory_entry_t reclaim = region(0x1000, 2,
		BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM);
	boot_memory_entry_t nvs = region(0x4000, 1,
		BOOT_MEMORY_FIRMWARE_ACPI_NVS);
	boot_memory_entry_t runtime = region(0x8000, 1,
		BOOT_MEMORY_FIRMWARE_RUNTIME_SERVICES);
	TEST_CHECK(firmware_memory_capture(&reclaim) == 0);
	TEST_CHECK(firmware_memory_capture(&runtime) == 0);
	TEST_CHECK(firmware_memory_capture(&nvs) == 0);
	TEST_CHECK(firmware_memory_region_count() == 2);
	TEST_CHECK(firmware_memory_region_at(0)->physical_start == 0x1000
		&& firmware_memory_region_at(0)->page_count == 2
		&& firmware_memory_region_at(0)->firmware_class
			== BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM);
	TEST_CHECK(firmware_memory_region_at(1)->physical_start == 0x4000
		&& firmware_memory_region_at(1)->page_count == 1
		&& firmware_memory_region_at(1)->firmware_class
			== BOOT_MEMORY_FIRMWARE_ACPI_NVS);
	TEST_CHECK(firmware_memory_region_at(2) == NULL);

	/* 连续且同类区域合并；不同类不合并。 */
	boot_memory_entry_t adjacent = region(0x3000, 1,
		BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM);
	TEST_CHECK(firmware_memory_capture(&adjacent) == 0);
	TEST_CHECK(firmware_memory_region_count() == 2);
	TEST_CHECK(firmware_memory_region_at(0)->page_count == 3);

	/* 重叠、未对齐和零页都必须使 ledger incomplete。 */
	firmware_memory_reset();
	TEST_CHECK(firmware_memory_capture(&reclaim) == 0);
	boot_memory_entry_t overlap = region(0x2000, 1,
		BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM);
	TEST_CHECK(firmware_memory_capture(&overlap) == -EINVAL);
	TEST_CHECK(!firmware_memory_ledger_complete());
	TEST_CHECK(firmware_memory_capture(&nvs) == -EINVAL);

	firmware_memory_reset();
	boot_memory_entry_t unaligned = region(0x1001, 1,
		BOOT_MEMORY_FIRMWARE_ACPI_NVS);
	TEST_CHECK(firmware_memory_capture(&unaligned) == -EINVAL);
	TEST_CHECK(!firmware_memory_ledger_complete());

	firmware_memory_reset();
	boot_memory_entry_t empty = region(0x1000, 0,
		BOOT_MEMORY_FIRMWARE_ACPI_NVS);
	TEST_CHECK(firmware_memory_capture(&empty) == -EINVAL);
	TEST_CHECK(!firmware_memory_ledger_complete());

	/* RSDP 页：已在区域内是 no-op，区域外新增一页，重复也 no-op。 */
	firmware_memory_reset();
	TEST_CHECK(firmware_memory_capture(&reclaim) == 0);
	TEST_CHECK(firmware_memory_include_rsdp(0x2000) == 0);
	TEST_CHECK(firmware_memory_region_count() == 1);
	TEST_CHECK(firmware_memory_include_rsdp(0x4000) == 0);
	TEST_CHECK(firmware_memory_region_count() == 2);
	TEST_CHECK(firmware_memory_region_at(1)->physical_start == 0x4000
		&& firmware_memory_region_at(1)->page_count == 1);
	TEST_CHECK(firmware_memory_include_rsdp(0x4000) == 0);
	TEST_CHECK(firmware_memory_region_count() == 2);
	TEST_CHECK(firmware_memory_include_rsdp(0x3001) == -EINVAL);
	TEST_CHECK(firmware_memory_ledger_complete());

	firmware_memory_reset();
	return true;
}
