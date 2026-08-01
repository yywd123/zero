#pragma once

#include <kernel/device.h>
#include <uacpi/acpi.h>

typedef int (*acpi_madt_entry_callback_t)(
	const struct acpi_entry_hdr *entry, void *context);

void acpi_init(void);
uacpi_status acpi_load_namespace(void);
void acpi_save_rsdp(uint64_t phys);

/* Validate signature, revision, declared length and both ACPI checksums. */
int acpi_validate_rsdp(const struct acpi_rsdp *rsdp, size_t mapped_size);

extern device_t *g_acpi_root_device;

void acpi_discover_devices(void);
void acpi_dump_device_tree(void);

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

/* _STA: present + enabled + functioning are required for publication. */
bool acpi_device_sta_enabled(uint64_t sta);

/* PCI _ADR 只允许 device bits 20:16 和 function bits 2:0。 */
bool acpi_pci_adr_decode(uint64_t adr, uint8_t *device, uint8_t *function);
/* PCI _ADR only applies when the direct firmware parent provides a PCI bus. */
bool acpi_pci_adr_context_valid(bool parent_provides_pci_bus,
	bool pci_bus_available, bool direct_parent_matches);
