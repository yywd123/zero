#pragma once

#include <kernel/address_space.h>
#include <kernel/capability.h>
#include <kernel/kobject.h>

#include <stddef.h>
#include <stdint.h>

/*
 * P2b 的 Kernel 内部窗口模型。
 *
 * 这个对象只描述 MCFG allocation 派生出的只读范围：segment、bus 区间、
 * 物理起点和长度。它不提供物理基址给用户，也不创建 device record、
 * claim、IRQ 或 DMA authority。
 *
 * 公共 OPEN/DESCRIBE/MAP 的 syscall 形状尚未接线；本层先固定范围校验和
 * describe 事实，避免在页表/吊销语义确定前冻结 ABI。
 */

#define PCI_WINDOW_MAX_REGIONS 8U

typedef struct pci_window_region {
	uint16_t segment;
	uint8_t start_bus;
	uint8_t end_bus;
	uint32_t reserved;
	uint64_t physical_start;
	uint64_t length;
} pci_window_region_t;

typedef struct pci_window_mapping pci_window_mapping_t;

typedef struct pci_window {
	kobject_t object;
	uint32_t window_index;
	size_t region_count;
	capability_dependency_t close_dependency;
	capability_authority_ref_t close_authority;
	capability_dependency_t authority_dependency;
	capability_table_t *owner_table;
	cap_handle_t window_handle;
	pci_window_region_t regions[PCI_WINDOW_MAX_REGIONS];
} pci_window_t;

typedef struct pci_window_descriptor {
	uint16_t segment;
	uint8_t start_bus;
	uint8_t end_bus;
	uint32_t flags;
	uint64_t length;
} pci_window_descriptor_t;

/*
 * 从显式提供的 MCFG allocation 记录建立窗口。生产路径必须使用已经过
 * ACPI/MCFG 结构校验的同源记录；这个入口不读取任意用户提供的物理地址。
 * 成功返回 0，*out_window 持有初始 kobject reference。
 */
int pci_window_create(const pci_window_region_t *regions, size_t count,
		pci_window_t **out_window);

/*
 * 从当前启动的 MCFG allocation 建立单窗口对象。index 只是本次启动的选择器；
 * 不读取调用者提供的物理地址，也不把 index 当作设备 locator。
 */
int pci_window_create_from_mcfg(uint32_t index, pci_window_t **out_window);
void pci_window_put(pci_window_t *window);
int pci_window_bind_close(pci_window_t *window, capability_table_t *table,
		cap_handle_t handle);
int pci_window_bind_authority(pci_window_t *window, capability_table_t *table,
		cap_handle_t authority_handle, cap_handle_t window_handle);
int pci_window_map(pci_window_t *window, address_space_t *address_space,
		uint64_t offset, uint64_t length, uintptr_t vaddr);
int pci_window_unmap(pci_window_t *window, address_space_t *address_space,
		uintptr_t vaddr, uint64_t length);

/* 只返回 identity 和长度，不返回物理基址。 */
int pci_window_describe(const pci_window_t *window, size_t index,
		pci_window_descriptor_t *out_descriptor);

/*
 * 校验一次只读映射请求。要求：
 *   - index 有效；
 *   - offset/length 非零且按 4 KiB 对齐；
 *   - [offset, offset+length) 完全落在该 allocation 内；
 *   - vaddr 非零、按 4 KiB 对齐，并在用户地址范围内。
 * 成功只表示请求可以在后续映射层使用，不安装 PTE、不产生 authority。
 */
int pci_window_validate_map(const pci_window_t *window, size_t index,
		uint64_t offset, uint64_t length, uintptr_t vaddr);

int64_t pci_window_open_syscall(process_t *process,
		cap_handle_t authority_handle, uint64_t window_index,
		uintptr_t user_handle);
int64_t pci_window_describe_syscall(process_t *process,
		cap_handle_t window_handle, uintptr_t user_descriptor,
		uint64_t capacity, uint64_t flags);
int64_t pci_window_map_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t offset, uint64_t length,
		uint64_t vaddr, uint64_t flags);
int64_t pci_window_unmap_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t vaddr, uint64_t length);

#ifdef ZERO_HOST_TEST
int pci_window_create_for_test(const pci_window_region_t *regions,
		size_t count, pci_window_t **out_window);
#endif
