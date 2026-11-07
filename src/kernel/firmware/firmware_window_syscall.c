#include <kernel/firmware_window.h>

#include <kernel/capability.h>
#include <kernel/process.h>
#include <kernel/user_copy.h>

#include <zero/experimental/firmware_window.h>

static int firmware_window_lookup(process_t *process, cap_handle_t handle,
		uint64_t right, firmware_window_t **out_window,
		kobject_t **out_base) {
	if(!process || !out_window || !out_base) return -EINVAL;
	*out_window = NULL;
	*out_base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_FIRMWARE_WINDOW, right, out_base);
	if(ret != 0) return ret;
	*out_window = container_of(*out_base, firmware_window_t, object);
	return 0;
}

int64_t firmware_window_describe_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t region_index,
		uintptr_t user_buffer, uint64_t capacity, uint64_t flags) {
	if(region_index > UINT32_MAX || capacity > UINT32_MAX
			|| flags != 0 || capacity < sizeof(
				zero_experimental_firmware_window_region_record_t))
		return -EINVAL;
	firmware_window_t *window = NULL;
	kobject_t *base = NULL;
	int ret = firmware_window_lookup(process, window_handle,
		ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_DESCRIBE, &window, &base);
	if(ret != 0) return ret;
	const firmware_memory_region_t *region = firmware_window_region_at(window,
		(size_t)region_index);
	if(!region) ret = -ERANGE;
	if(ret == 0) {
		zero_experimental_firmware_window_region_record_t record = {
			.size = sizeof(record),
			.flags = 0,
			.physical_start = region->physical_start,
			.bytes = region->page_count << MEM_4KSHIFT,
			.region_index = (uint32_t)region_index,
			.region_kind = region->firmware_class
				== BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM
				? ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_REGION_ACPI_RECLAIM
				: ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_REGION_ACPI_NVS,
		};
		ret = copy_to_user((void *)user_buffer, &record, sizeof(record));
		if(ret == 0) ret = (int)sizeof(record);
	}
	kobject_put(base);
	return ret;
}

int64_t firmware_window_map_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t region_index, uint64_t offset,
		uint64_t length, uint64_t vaddr, uint64_t flags) {
	if(flags != 0 || region_index > UINT32_MAX)
		return -EINVAL;
	firmware_window_t *window = NULL;
	kobject_t *base = NULL;
	int ret = firmware_window_lookup(process, window_handle,
		ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_MAP, &window, &base);
	if(ret == 0) ret = firmware_window_map(window, &process->address_space,
		(size_t)region_index, offset, length, (uintptr_t)vaddr);
	kobject_put(base);
	return ret;
}

int64_t firmware_window_unmap_syscall(process_t *process,
		cap_handle_t window_handle, uint64_t vaddr, uint64_t length) {
	firmware_window_t *window = NULL;
	kobject_t *base = NULL;
	int ret = firmware_window_lookup(process, window_handle,
		ZERO_EXPERIMENTAL_FIRMWARE_WINDOW_RIGHT_UNMAP, &window, &base);
	if(ret == 0) ret = firmware_window_unmap(window, &process->address_space,
		(uintptr_t)vaddr, length);
	kobject_put(base);
	if(ret == 0) kobject_reap(FIRMWARE_WINDOW_MAPPING_POOL_CAPACITY);
	return ret;
}
