#pragma once

#include <zero/abi.h>
#include <zero/runtime.h>

/*
 * Experimental PCI configuration window ABI epoch 1。
 *
 * 这是 PCI-specific 的薄 adapter：对象 identity 来自当前启动的 MCFG
 * allocation，不由调用者提供物理地址。DESCRIBE 只返回 segment/bus 区间和
 * 长度，不返回 physical base。当前切片没有 MAP；映射/吊销在 T-WIN-2 单独
 * 冻结，避免 close 与 PTE 生命周期先被写死。
 */

#define ZERO_EXPERIMENTAL_PCI_WINDOW_ABI_EPOCH 1U

#define ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_DESCRIBE (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_MAP (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_UNMAP (UINT64_C(1) << 2)
#define ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_DESCRIBE \
		| ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_MAP \
		| ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_UNMAP | CAP_RIGHT_CLOSE)

#define ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_OPEN UINT64_C(0x7f000d00)
#define ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_DESCRIBE UINT64_C(0x7f000d01)
#define ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_MAP UINT64_C(0x7f000d02)
#define ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_UNMAP UINT64_C(0x7f000d03)

typedef struct zero_experimental_pci_window_descriptor {
	uint32_t size;
	uint32_t flags;
	uint16_t segment;
	uint8_t start_bus;
	uint8_t end_bus;
	uint64_t length;
	uint32_t window_index;
	uint32_t reserved;
} zero_experimental_pci_window_descriptor_t;

static inline int64_t zero_experimental_pci_window_open(uint64_t catalog,
		uint32_t window_index, uint64_t *out_window) {
	return zero_syscall6(ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_OPEN,
		catalog, window_index, (uintptr_t)out_window, 0, 0, 0);
}

static inline int64_t zero_experimental_pci_window_describe(uint64_t window,
		zero_experimental_pci_window_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_DESCRIBE,
		window, (uintptr_t)descriptor, sizeof(*descriptor), 0, 0, 0);
}

static inline int64_t zero_experimental_pci_window_map(uint64_t window,
		uint64_t offset, uint64_t length, uintptr_t vaddr) {
	return zero_syscall6(ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_MAP,
		window, offset, length, vaddr, 0, 0);
}

static inline int64_t zero_experimental_pci_window_unmap(uint64_t window,
		uintptr_t vaddr, uint64_t length) {
	return zero_syscall6(ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_UNMAP,
		window, vaddr, length, 0, 0, 0);
}
