#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * ACPI immutable snapshot directory。
 *
 * Kernel 从已接纳的 ACPI 表闭包复制出一块只读缓冲；userspace 只能通过
 * orig_base 把固件表引用解析到快照偏移。目录不是第二份 authority：表内容
 * 仍来自 boot environment，校验与预算由 Kernel 在建立快照时完成。
 *
 * 布局与预算的契约 owner 是 doc/roadmap/device-publication.md 的“快照头”与
 * “P3b 实现基线”两节。
 */

#define ACPI_SNAPSHOT_MAGIC UINT32_C(0x5043415a) /* 'ZACP' */
#define ACPI_SNAPSHOT_VERSION 1U
/* 目录记录总数，含 RSDP、XSDT/RSDT 根表与 FADT 引用的 DSDT。 */
#define ACPI_SNAPSHOT_MAX_TABLES 32U
#define ACPI_SNAPSHOT_MAX_BYTES (1024U * 1024U)
#define ACPI_SNAPSHOT_ALIGNMENT 8U

struct acpi_snapshot_source {
	const void *bytes;
	size_t length;
	uint64_t orig_base;
	bool rsdp;
};

struct __attribute__((packed)) acpi_snapshot_record {
	uint64_t orig_base;
	uint32_t offset; /* 从快照起点算起，包含 header */
	uint32_t length;
	uint8_t signature[4]; /* RSDP 归一化为 "RSDP"；SDT 取表头前四字节 */
	uint8_t reserved[4];
};

struct __attribute__((packed)) acpi_snapshot_header {
	uint32_t magic;
	uint16_t version;
	uint16_t table_count;
	uint32_t total_bytes; /* header + 对齐后的表内容 */
	uint32_t reserved;
	struct acpi_snapshot_record tables[ACPI_SNAPSHOT_MAX_TABLES];
};

size_t acpi_snapshot_header_size(void);

/*
 * 只校验并计算所需字节数，不写 buffer。失败时 *out_bytes 不变。
 * 返回 -EINVAL（源非法/缺 RSDP/重复或重叠）、-ENOSPC（超过表数或字节预算）。
 */
int acpi_snapshot_measure(const struct acpi_snapshot_source *sources,
		size_t count, size_t *out_bytes);

/*
 * 两阶段建立：先完整校验，确认 capacity 足够后才写入。任何源失败都不会
 * 留下部分快照。表内容按输入顺序排列，每张表按 8 字节对齐，间隙清零。
 */
int acpi_snapshot_build(const struct acpi_snapshot_source *sources,
		size_t count, void *buffer, size_t capacity, size_t *out_bytes);
