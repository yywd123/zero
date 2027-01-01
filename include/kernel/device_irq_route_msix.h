#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * 候选 MSI-X route 状态机（host-only 切片，contract 见
 * doc/roadmap/xhci-hid-profile.md）。
 *
 * 只负责一个 MSI-X table entry 的 install-masked / unmask / mask / revoke
 * 顺序和 readback 校验；不解析 PCI config、不访问 BAR、不注册 CPU handler，
 * 也不构成公共 ABI。实际 table access 与 handler/vector 清理由 backend 提供。
 */

#define DEVICE_IRQ_ROUTE_MSIX_MAX_TABLE_ENTRY 2047U

typedef struct device_irq_route_msix_identity {
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	uint16_t table_entry;
} device_irq_route_msix_identity_t;

typedef struct device_irq_route_msix_backend {
	int (*write_entry)(void *private,
		const device_irq_route_msix_identity_t *identity,
		uint64_t address, uint32_t data, bool masked);
	int (*read_entry)(void *private,
		const device_irq_route_msix_identity_t *identity,
		uint64_t *address, uint32_t *data, bool *masked);
	/* 仅在 entry 已 mask 且 readback 成功后调用；不得再产生新的投递。 */
	int (*uninstall)(void *private,
		const device_irq_route_msix_identity_t *identity);
} device_irq_route_msix_backend_t;

typedef enum device_irq_route_msix_state {
	DEVICE_IRQ_ROUTE_MSIX_ACQUIRED = 1,
	DEVICE_IRQ_ROUTE_MSIX_INSTALLED_MASKED,
	DEVICE_IRQ_ROUTE_MSIX_UNMASKED,
	DEVICE_IRQ_ROUTE_MSIX_MASKED,
	DEVICE_IRQ_ROUTE_MSIX_REVOKED,
	DEVICE_IRQ_ROUTE_MSIX_FAULTED,
} device_irq_route_msix_state_t;

typedef struct device_irq_route_msix {
	device_irq_route_msix_identity_t identity;
	uint8_t vector;
	uint64_t message_address;
	uint32_t message_data;
	uint64_t owner_generation;
	device_irq_route_msix_state_t state;
	const device_irq_route_msix_backend_t *backend;
	void *private;
} device_irq_route_msix_t;

int device_irq_route_msix_acquire(device_irq_route_msix_t *route,
		const device_irq_route_msix_backend_t *backend, void *private,
		const device_irq_route_msix_identity_t *identity, uint8_t vector,
		uint64_t message_address, uint32_t message_data,
		uint64_t owner_generation);
int device_irq_route_msix_install_masked(device_irq_route_msix_t *route);
int device_irq_route_msix_unmask(device_irq_route_msix_t *route);
int device_irq_route_msix_mask(device_irq_route_msix_t *route);
int device_irq_route_msix_revoke(device_irq_route_msix_t *route);
device_irq_route_msix_state_t device_irq_route_msix_state(
		const device_irq_route_msix_t *route);
