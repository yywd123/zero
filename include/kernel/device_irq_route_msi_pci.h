#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <kernel/device_irq_route_msix_pci.h>

/*
 * PCI MSI capability 的发现和单 vector message 编程序列。
 *
 * 与 MSI-X 共用 PCI config 访问 ops/address 类型；这里只负责枚举
 * capability chain、写 message address/data 和 enable 位，不做消息路由
 * 策略或 authority 判断。硬件访问由调用者通过 ops 注入。
 */

#define DEVICE_IRQ_ROUTE_MSI_PCI_CAP_ID 0x05u
#define DEVICE_IRQ_ROUTE_MSI_PCI_MAX_CAPS 48u

typedef device_irq_route_msix_pci_address_t device_irq_route_msi_pci_address_t;
typedef device_irq_route_msix_pci_ops_t device_irq_route_msi_pci_ops_t;

typedef struct device_irq_route_msi_pci_cap {
	uint16_t capability_offset;
	uint16_t message_control;
	uint8_t message_data_offset;
	bool is_64bit;
} device_irq_route_msi_pci_cap_t;

int device_irq_route_msi_pci_discover(
		const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		device_irq_route_msi_pci_cap_t *out);

/*
 * 在 MSI disable 状态下写入一个 message 的 address/data 并回读确认。
 * 设备仍保持禁用，直到 set_enabled(true)。失败返回负错误码。
 */
int device_irq_route_msi_pci_install_masked(
		const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		const device_irq_route_msi_pci_cap_t *cap,
		uint64_t message_address, uint32_t message_data);

int device_irq_route_msi_pci_set_enabled(
		const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		const device_irq_route_msi_pci_cap_t *cap, bool enabled,
		bool *out_verified);

/*
 * 关闭 MSI 并清空 message address/data，回读确认；用于 revoke/失败清理。
 */
int device_irq_route_msi_pci_clear(
		const device_irq_route_msi_pci_ops_t *ops,
		const device_irq_route_msi_pci_address_t *address,
		const device_irq_route_msi_pci_cap_t *cap);
