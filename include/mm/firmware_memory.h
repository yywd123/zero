#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <boot/environment.h>

/*
 * Boot firmware memory ledger。
 *
 * 这是 Kernel 内部 boot 状态，不是用户 ABI：没有 syscall、capability 或
 * include/zero 公共导出。root 不能直接查询它；未来只通过独立的
 * firmware_window 对象消费，且该 ABI 不得暴露 EFI 类型或 provider 编码。
 *
 * 只保存 boot memory map 中已分类的 ACPI reclaim/NVS 区域；它记录的是
 * firmware-owned 物理页，不是 buddy 页，也不是 device authority。
 * 当前实现不映射、不复制、不释放，只提供后续 firmware window 的输入。
 */

#define FIRMWARE_MEMORY_REGION_CAPACITY 64U

typedef struct firmware_memory_region {
	uintptr_t physical_start;
	uint64_t page_count;
	boot_memory_firmware_class_t firmware_class;
} firmware_memory_region_t;

/* 清空账本；只在 boot 初始化或 host 测试中使用。 */
void firmware_memory_reset(void);

/*
 * 记录一个 boot memory entry。只接受 ACPI reclaim/NVS；其他类型忽略。
 * 成功返回 0；区域重叠、溢出或容量不足时返回错误，并永久把 ledger 标记为
 * incomplete，后续 firmware window 必须 fail closed。
 */
int firmware_memory_capture(const boot_memory_entry_t *entry);

/*
 * 把已由 ACPI 读取器验证的 RSDP 所在页纳入 ledger。它可能落在已有的
 * ACPI reclaim/NVS 区域内（no-op），也可能由 boot firmware 单独保留。
 * 只接受 4 KiB 对齐地址；成功后 ledger 仍保持 complete。
 */
int firmware_memory_include_rsdp(uintptr_t physical);

size_t firmware_memory_region_count(void);
const firmware_memory_region_t *firmware_memory_region_at(size_t index);
bool firmware_memory_ledger_complete(void);
