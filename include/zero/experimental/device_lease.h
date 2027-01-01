#pragma once

#include <stdint.h>

/*
 * 单 PCI function 的窄 device lease：只给 production root 使用。
 *
 * lease 拥有 VT-d isolated domain、隔离的 DMA role 页、MSI-X entry0 route
 * 和 Bus Master 的开关顺序；driver 只拿到 role 页的内存 cap、IOVA 和
 * MMIO 窗口（通过现有 resource grant 另行申请）。
 */
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_ABI_EPOCH UINT16_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_MAX_ROLES 80U
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_ROLE_BYTES UINT64_C(0x1000)

#define ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_OPEN UINT64_C(0x7f000f00)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_DMA_ROLE UINT64_C(0x7f000f01)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_ALLOW UINT64_C(0x7f000f02)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_MSIX_ROUTE UINT64_C(0x7f000f03)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_ARM UINT64_C(0x7f000f04)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_REVOKE UINT64_C(0x7f000f05)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_WAIT_IRQ UINT64_C(0x7f000f06)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_WAIT_IRQ_NONBLOCK 0x0001u

#define ZERO_EXPERIMENTAL_DEVICE_LEASE_DIR_TO_DEVICE UINT16_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_DIR_FROM_DEVICE UINT16_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_DIR_BIDIRECTIONAL UINT16_C(3)

/* bdf = (segment << 32) | (bus << 16) | (device << 8) | function */
#define ZERO_EXPERIMENTAL_DEVICE_LEASE_BDF(segment, bus, device, function) \
	(((uint64_t)(segment) << 32) | ((uint64_t)(bus) << 16) \
	 | ((uint64_t)(device) << 8) | (uint64_t)(function))

typedef struct zero_experimental_device_lease_dma_role_result {
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;
	uint64_t memory_handle;
	uint64_t iova;
	uint64_t reserved;
} zero_experimental_device_lease_dma_role_result_t;

typedef struct zero_experimental_device_lease_irq_event {
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;
	uint64_t sequence;
	uint64_t reserved;
} zero_experimental_device_lease_irq_event_t;
