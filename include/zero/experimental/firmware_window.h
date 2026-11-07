#pragma once

#include <zero/abi.h>
#include <zero/runtime.h>

/*
 * Experimental firmware window ABI epoch 1。
 *
 * 对象只暴露 boot 已声明 firmware 区域的只读映射；不提供 write/protect/
 * free，也不把 region 变成 device authority。
 */

#define ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_ABI_EPOCH 1U

#define ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_DESCRIBE (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_MAP (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_UNMAP (UINT64_C(1) << 2)
#define ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_DESCRIBE \
		| ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_MAP \
		| ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_UNMAP \
		| CAP_RIGHT_CLOSE)

#define ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_DESCRIBE UINT64_C(0x7f000c00)
#define ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_MAP UINT64_C(0x7f000c01)
#define ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_UNMAP UINT64_C(0x7f000c02)

typedef enum zero_experimental_firmware_window_region_kind {
	ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_REGION_ACPI_RECLAIM = 1,
	ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_REGION_ACPI_NVS = 2,
} zero_experimental_firmware_window_region_kind_t;

typedef struct zero_experimental_firmware_window_region_record {
	uint32_t size;
	uint32_t flags;
	uint64_t physical_start;
	uint64_t bytes;
	uint32_t region_index;
	uint32_t region_kind;
} zero_experimental_firmware_window_region_record_t;

static inline int64_t zero_experimental_firmware_window_describe(
		uint64_t window, uint32_t region_index,
		zero_experimental_firmware_window_region_record_t *record) {
	return zero_syscall6(
		ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_DESCRIBE,
		window, region_index, (uintptr_t)record, sizeof(*record), 0, 0);
}

static inline int64_t zero_experimental_firmware_window_map(uint64_t window,
		uint32_t region_index, uint64_t offset, uint64_t length,
		uint64_t vaddr) {
	return zero_syscall6(ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_MAP,
		window, region_index, offset, length, vaddr, 0);
}

static inline int64_t zero_experimental_firmware_window_unmap(uint64_t window,
		uint64_t vaddr, uint64_t length) {
	return zero_syscall6(ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_SYSCALL_UNMAP,
		window, vaddr, length, 0, 0, 0);
}
