#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * 窄 ACPI 表读取器。
 *
 * 只提供内核实际消费的静态表访问：RSDP 校验、RSDT/XSDT 遍历、按签名查找。
 * 不实现 AML、namespace、operation region、事件或电源管理——这些不属于
 * Kernel 的职责，见 doc/implementation/firmware-tables.md。
 *
 * 表内容通过 direct map 读取，不做可写映射。
 */

#define ACPI_RSDP_V1_SIZE 20U
#define ACPI_SDT_HEADER_SIZE 36U
#define ACPI_MAX_TABLES 96U

struct __attribute__((packed)) acpi_sdt_hdr {
	char signature[4];
	uint32_t length;
	uint8_t revision;
	uint8_t checksum;
	char oemid[6];
	char oem_table_id[8];
	uint32_t oem_revision;
	uint32_t creator_id;
	uint32_t creator_revision;
};

struct __attribute__((packed)) acpi_rsdp {
	char signature[8];
	uint8_t checksum;
	char oemid[6];
	uint8_t revision;
	uint32_t rsdt_addr;

	/* revision >= 2 时有效 */
	uint32_t length;
	uint64_t xsdt_addr;
	uint8_t extended_checksum;
	uint8_t rsvd[3];
};

struct __attribute__((packed)) acpi_rsdt {
	struct acpi_sdt_hdr hdr;
	uint32_t entries[];
};

struct __attribute__((packed)) acpi_xsdt {
	struct acpi_sdt_hdr hdr;
	uint64_t entries[];
};

struct __attribute__((packed)) acpi_gas {
	uint8_t address_space_id;
	uint8_t register_bit_width;
	uint8_t register_bit_offset;
	uint8_t access_size;
	uint64_t address;
};

#define ACPI_ADDRESS_SPACE_SYSTEM_MEMORY 0

/* ---- MADT ---- */

#define ACPI_MADT_ENTRY_TYPE_LAPIC 0U
#define ACPI_MADT_ENTRY_TYPE_IOAPIC 1U
#define ACPI_MADT_ENTRY_TYPE_INTERRUPT_SOURCE_OVERRIDE 2U
#define ACPI_MADT_ENTRY_TYPE_LAPIC_ADDRESS_OVERRIDE 5U
#define ACPI_MADT_ENTRY_TYPE_LOCAL_X2APIC 9U

#define ACPI_MADT_POLARITY_MASK 0b11
#define ACPI_MADT_POLARITY_CONFORMING 0b00
#define ACPI_MADT_POLARITY_ACTIVE_HIGH 0b01
#define ACPI_MADT_POLARITY_ACTIVE_LOW 0b11

#define ACPI_MADT_TRIGGERING_MASK 0b1100
#define ACPI_MADT_TRIGGERING_CONFORMING 0b0000
#define ACPI_MADT_TRIGGERING_EDGE 0b0100
#define ACPI_MADT_TRIGGERING_LEVEL 0b1100

struct __attribute__((packed)) acpi_entry_hdr {
	uint8_t type;
	uint8_t length;
};

struct __attribute__((packed)) acpi_madt {
	struct acpi_sdt_hdr hdr;
	uint32_t local_interrupt_controller_address;
	uint32_t flags;
	struct acpi_entry_hdr entries[];
};

struct __attribute__((packed)) acpi_madt_lapic {
	struct acpi_entry_hdr hdr;
	uint8_t uid;
	uint8_t id;
	uint32_t flags;
};

struct __attribute__((packed)) acpi_madt_x2apic {
	struct acpi_entry_hdr hdr;
	uint16_t rsvd;
	uint32_t id;
	uint32_t flags;
	uint32_t uid;
};

struct __attribute__((packed)) acpi_madt_lapic_address_override {
	struct acpi_entry_hdr hdr;
	uint16_t rsvd;
	uint64_t address;
};

struct __attribute__((packed)) acpi_madt_ioapic {
	struct acpi_entry_hdr hdr;
	uint8_t id;
	uint8_t rsvd;
	uint32_t address;
	uint32_t gsi_base;
};

struct __attribute__((packed)) acpi_madt_interrupt_source_override {
	struct acpi_entry_hdr hdr;
	uint8_t bus;
	uint8_t source;
	uint32_t gsi;
	uint16_t flags;
};

/* ---- MCFG ---- */

struct __attribute__((packed)) acpi_mcfg_allocation {
	uint64_t address;
	uint16_t segment;
	uint8_t start_bus;
	uint8_t end_bus;
	uint32_t rsvd;
};

struct __attribute__((packed)) acpi_mcfg {
	struct acpi_sdt_hdr hdr;
	uint64_t rsvd;
	struct acpi_mcfg_allocation entries[];
};

/* ---- HPET ---- */

struct __attribute__((packed)) acpi_hpet {
	struct acpi_sdt_hdr hdr;
	uint32_t block_id;
	struct acpi_gas address;
	uint8_t number;
	uint16_t min_clock_tick;
	uint8_t flags;
};

_Static_assert(sizeof(struct acpi_sdt_hdr) == 36, "ACPI SDT header layout");
_Static_assert(sizeof(struct acpi_rsdp) == 36, "RSDP layout");
_Static_assert(sizeof(struct acpi_madt) == 44, "MADT layout");
_Static_assert(sizeof(struct acpi_madt_lapic) == 8, "MADT LAPIC layout");
_Static_assert(sizeof(struct acpi_madt_x2apic) == 16, "MADT x2APIC layout");
_Static_assert(sizeof(struct acpi_madt_ioapic) == 12, "MADT IOAPIC layout");
_Static_assert(sizeof(struct acpi_madt_interrupt_source_override) == 10,
	"MADT ISO layout");
_Static_assert(sizeof(struct acpi_mcfg_allocation) == 16, "MCFG allocation layout");
_Static_assert(sizeof(struct acpi_hpet) == 56, "HPET layout");

/* 从启动环境取 RSDP、校验并建立表索引。0 表示成功。 */
int acpi_tables_init(void);
/* 按 4 字节签名查找表；返回 direct map 中的只读指针与长度。 */
int acpi_table_find(const char signature[4], const void **table, size_t *length);
size_t acpi_table_count(void);

/*
 * 从已接纳的 RSDP + 表闭包（含根表与 FADT 引用的 DSDT）建立 immutable snapshot 目录。
 * buffer 由调用者拥有；失败在写入前返回，不产生部分快照。
 * 无有效闭包/缺 FADT/DSDT 返回 -ENODEV/-ENOENT；预算不足返回 -ENOSPC。
 */
int acpi_snapshot_from_tables(void *buffer, size_t capacity, size_t *out_bytes);

/*
 * 从 FADT 的 x_dsdt/dsdt 字段解析 DSDT 物理地址。
 * acpi_fadt_dsdt_extract 只做字段读取，供 host 测试与内部复用；
 * acpi_fadt_dsdt_physical 从已索引表中查 FACP。
 */
int acpi_fadt_dsdt_extract(const void *fadt, size_t length,
		uint64_t *out_physical);
int acpi_fadt_dsdt_physical(uint64_t *out_physical);
uint64_t acpi_rsdp_physical(void);
/* 校验 RSDP 签名、长度与校验和（含 v2 扩展校验和）。 */
int acpi_validate_rsdp(const struct acpi_rsdp *rsdp, size_t mapped_size);

/* ---- MADT 解释 ---- */

typedef int (*acpi_madt_entry_callback_t)(
	const struct acpi_entry_hdr *entry, void *context);

/* 验证 MADT 总长度和每个通用 entry 边界后逐项调用 callback。 */
int acpi_madt_for_each(const struct acpi_madt *madt,
	acpi_madt_entry_callback_t callback, void *context);

#define ACPI_MAX_IOAPICS 8
#define ACPI_MAX_INTERRUPT_OVERRIDES 16

struct acpi_interrupt_topology {
	struct acpi_madt_ioapic ioapics[ACPI_MAX_IOAPICS];
	size_t ioapic_count;
	struct acpi_madt_interrupt_source_override
		overrides[ACPI_MAX_INTERRUPT_OVERRIDES];
	size_t override_count;
};

/* 解析并验证当前内核支持的 MADT IOAPIC/ISO 拓扑。 */
int acpi_madt_parse_interrupt_topology(const struct acpi_madt *madt,
	struct acpi_interrupt_topology *topology);
/* Ordinary ISA lines default to active-high/edge when no ISO is present. */
int acpi_madt_route_isa_irq(const struct acpi_interrupt_topology *topology,
	uint8_t source, uint32_t *gsi, uint16_t *flags);
/* SCI keeps the ACPI-defined active-low/level default. */
int acpi_madt_route_sci_irq(const struct acpi_interrupt_topology *topology,
	uint8_t source, uint32_t *gsi, uint16_t *flags);
