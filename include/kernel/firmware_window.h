#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <kernel/address_space.h>
#include <kernel/capability.h>
#include <kernel/kobject.h>
#include <mm/firmware_memory.h>
#include <utils/lock.h>
#include <zero/experimental/firmware_window.h>

/*
 * Firmware window 的 Kernel 内部阶段。
 *
 * 当前只实现“选择哪些 boot ledger 区域、如何校验一个区域内的只读映射请求”；
 * 还没有用户可见 cap、PTE 安装或 construction attachment。对象不拥有固件页，
 * 不释放页，也不允许写/执行映射。
 */

#define FIRMWARE_WINDOW_MAPPING_POOL_CAPACITY 8U
#define FIRMWARE_WINDOW_MAX_REGIONS FIRMWARE_MEMORY_REGION_CAPACITY

typedef struct firmware_window {
	kobject_t object;
	firmware_memory_region_t regions[FIRMWARE_WINDOW_MAX_REGIONS];
	size_t region_count;
} firmware_window_t;

/*
 * 从已完成的 boot ledger 建立 window。ledger 为空或 incomplete 时返回
 * -ENODEV，不建立部分窗口。
 */
int firmware_window_create_from_ledger(firmware_window_t **out_window);

/*
 * 校验一个只读映射请求。当前粒度是 4 KiB：
 *   - region_index 有效；
 *   - offset/length/vaddr 4 KiB 对齐，length > 0；
 *   - 范围完整落在该 region 内且不溢出；
 *   - vaddr 在 USER_VADDR_MIN..USER_VADDR_MAX 内。
 * 成功返回 0，不安装 PTE。
 */
int firmware_window_validate_map(firmware_window_t *window, size_t region_index,
		uint64_t offset, uint64_t length, uintptr_t vaddr);

/*
 * 安装只读、NX、WB 的用户 PTE。window 保留 region 的 firmware 页，不拥有/
 * 释放它们；mapping 随 address_space teardown 或显式 unmap 撤销。
 */
int firmware_window_map(firmware_window_t *window, address_space_t *address_space,
		size_t region_index, uint64_t offset, uint64_t length,
		uintptr_t vaddr);
int firmware_window_unmap(firmware_window_t *window,
		address_space_t *address_space, uintptr_t vaddr, uint64_t length);

size_t firmware_window_region_count(const firmware_window_t *window);
const firmware_memory_region_t *firmware_window_region_at(
		const firmware_window_t *window, size_t index);

int64_t firmware_window_describe_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t region_index,
		uintptr_t user_buffer, uint64_t capacity, uint64_t flags);
int64_t firmware_window_map_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t region_index, uint64_t offset,
		uint64_t length, uint64_t vaddr, uint64_t flags);
int64_t firmware_window_unmap_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t vaddr, uint64_t length);

#ifdef ZERO_HOST_TEST
/* 仅测试：用显式区域建立窗口，不依赖 boot ledger。 */
int firmware_window_create_for_test(const firmware_memory_region_t *regions,
		size_t count, firmware_window_t **out_window);
#endif
