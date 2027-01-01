#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * PCI MSI-X capability 的通用发现和 table entry 访问辅助。
 *
 * 这里不解析 driver 语义，只把 PCI config capability chain、MSI-X table
 * 的 BAR/offset 和 entry read/write 收拢到 route provider 的边界内。
 * 真实 PCI config / BAR 访问由调用者通过 ops 提供；host 测试可注入
 * 配置空间和 table 内存。
 */

#define DEVICE_IRQ_ROUTE_MSIX_PCI_CAP_ID 0x11u
#define DEVICE_IRQ_ROUTE_MSIX_PCI_MAX_CAPS 48u
#define DEVICE_IRQ_ROUTE_MSIX_PCI_MAX_TABLE_ENTRIES 2048u
#define DEVICE_IRQ_ROUTE_MSIX_PCI_CONFIG_SIZE 0x100u

typedef struct device_irq_route_msix_pci_address {
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
} device_irq_route_msix_pci_address_t;

typedef struct device_irq_route_msix_pci_ops {
	int (*read_config)(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t *value);
	int (*write_config)(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t value);
	/* offset 是相对 table BIR 对应 BAR 的字节偏移。 */
	int (*read_table)(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint32_t offset, uint32_t *value);
	int (*write_table)(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint32_t offset, uint32_t value);
	void *context;
} device_irq_route_msix_pci_ops_t;

typedef struct device_irq_route_msix_pci_cap {
	uint16_t capability_offset;
	uint16_t message_control;
	uint16_t table_size;
	uint8_t table_bir;
	uint32_t table_offset;
	uint8_t pba_bir;
	uint32_t pba_offset;
	uint32_t bar_length;
} device_irq_route_msix_pci_cap_t;

/*
 * 在 capability chain 中查找 MSI-X，并验证 table 位于 allowed_bir 对应
 * 的 BAR 内。capability chain 畸形、table 越出 BAR 或 BIR 不符时拒绝。
 */
int device_irq_route_msix_pci_discover(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		uint8_t allowed_bir, uint32_t bar_length,
		device_irq_route_msix_pci_cap_t *out);

int device_irq_route_msix_pci_set_enabled(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		const device_irq_route_msix_pci_cap_t *cap, bool enabled,
		bool *out_verified);

int device_irq_route_msix_pci_read_entry(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		const device_irq_route_msix_pci_cap_t *cap,
		uint16_t table_entry, uint64_t *out_address, uint32_t *out_data,
		bool *out_masked);

int device_irq_route_msix_pci_write_entry(
		const device_irq_route_msix_pci_ops_t *ops,
		const device_irq_route_msix_pci_address_t *address,
		const device_irq_route_msix_pci_cap_t *cap,
		uint16_t table_entry, uint64_t message_address, uint32_t data,
		bool masked);
