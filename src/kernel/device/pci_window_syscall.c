#include <kernel/pci_window.h>

#include <kernel/capability.h>
#include <kernel/process.h>
#include <kernel/user_copy.h>

#include <zero/experimental/device.h>
#include <zero/experimental/pci_window.h>
#include <zero/experimental/firmware_window.h>

static int pci_window_lookup(process_t *process, cap_handle_t handle,
		uint64_t right, pci_window_t **out_window, kobject_t **out_base) {
	if(!process || !out_window || !out_base) return -EINVAL;
	*out_window = NULL;
	*out_base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_PCI_WINDOW, right, out_base);
	if(ret != 0) return ret;
	*out_window = container_of(*out_base, pci_window_t, object);
	return 0;
}

int64_t pci_window_open_syscall(process_t *process, cap_handle_t authority_handle,
		uint64_t window_index, uintptr_t user_handle) {
	if(!process || !user_handle || window_index > UINT32_MAX)
		return -EINVAL;
	/* 配置空间窗口的 authority 是固件窗口：ECAM 是固件描述的资源，不归设备目录管。 */
	kobject_t *authority = NULL;
	int ret = capability_lookup(&process->capabilities, authority_handle,
		KOBJECT_TYPE_FIRMWARE_WINDOW,
		ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_DESCRIBE,
		&authority);
	if(ret != 0) return ret;
	kobject_put(authority);

	pci_window_t *window = NULL;
	ret = pci_window_create_from_mcfg((uint32_t)window_index, &window);
	if(ret != 0) return ret;
	window->window_index = (uint32_t)window_index;
	cap_handle_t handle = CAP_HANDLE_INVALID;
	ret = capability_install(&process->capabilities, &window->object,
		ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_MASK, CAP_ENTRY_REVOCABLE,
		&handle);
	if(ret == 0) ret = pci_window_bind_close(window,
		&process->capabilities, handle);
	if(ret == 0) ret = pci_window_bind_authority(window,
		&process->capabilities, authority_handle, handle);
	if(ret == 0) ret = copy_to_user((void *)user_handle, &handle,
		sizeof(handle));
	if(ret != 0 && handle != CAP_HANDLE_INVALID)
		(void)capability_close(&process->capabilities, handle);
	kobject_put(&window->object);
	return ret;
}

int64_t pci_window_map_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t offset, uint64_t length,
		uint64_t vaddr, uint64_t flags) {
	if(!process || flags != 0) return -EINVAL;
	pci_window_t *window = NULL;
	kobject_t *base = NULL;
	int ret = pci_window_lookup(process, window_handle,
		ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_MAP, &window, &base);
	if(ret == 0) ret = pci_window_map(window, &process->address_space,
		offset, length, (uintptr_t)vaddr);
	kobject_put(base);
	if(ret == 0) kobject_reap(8);
	return ret;
}

int64_t pci_window_unmap_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t vaddr, uint64_t length) {
	if(!process) return -EINVAL;
	pci_window_t *window = NULL;
	kobject_t *base = NULL;
	int ret = pci_window_lookup(process, window_handle,
		ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_UNMAP, &window, &base);
	if(ret == 0) ret = pci_window_unmap(window, &process->address_space,
		(uintptr_t)vaddr, length);
	kobject_put(base);
	if(ret == 0) kobject_reap(8);
	return ret;
}

int64_t pci_window_describe_syscall(process_t *process,
		cap_handle_t window_handle, uintptr_t user_descriptor,
		uint64_t capacity, uint64_t flags) {
	if(!process || !user_descriptor || flags != 0
			|| capacity < sizeof(zero_experimental_pci_window_descriptor_t))
		return -EINVAL;
	pci_window_t *window = NULL;
	kobject_t *base = NULL;
	int ret = pci_window_lookup(process, window_handle,
		ZERO_EXPERIMENTAL_PCI_WINDOW_RIGHT_DESCRIBE, &window, &base);
	if(ret != 0) return ret;
	pci_window_descriptor_t internal;
	ret = pci_window_describe(window, 0, &internal);
	if(ret == 0) {
		zero_experimental_pci_window_descriptor_t descriptor = {
			.size = sizeof(descriptor),
			.flags = 0,
			.segment = internal.segment,
			.start_bus = internal.start_bus,
			.end_bus = internal.end_bus,
			.length = internal.length,
			.window_index = window->window_index,
			.reserved = 0,
		};
		ret = copy_to_user((void *)user_descriptor, &descriptor,
			sizeof(descriptor));
		if(ret == 0) ret = (int)sizeof(descriptor);
	}
	kobject_put(base);
	return ret;
}
