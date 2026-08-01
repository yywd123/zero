#pragma once

#include <kernel/device_discovery_object.h>
#include <kernel/process.h>

int device_discovery_catalog_capability_install(process_t *process,
	device_discovery_catalog_object_t *catalog, uint64_t rights,
	cap_handle_t *out_handle);
int device_discovery_catalog_capability_scan(process_t *process,
	cap_handle_t catalog_handle, cap_handle_t *out_scan_handle);
int device_discovery_scan_capability_next(process_t *process,
	cap_handle_t scan_handle, cap_handle_t *out_view_handle);
typedef int (*device_discovery_scan_publish_t)(void *context, int status,
	cap_handle_t view_handle);
int device_discovery_scan_capability_next_publish(process_t *process,
	cap_handle_t scan_handle, device_discovery_scan_publish_t publish,
	void *context);
int device_discovery_view_capability_describe(process_t *process,
	cap_handle_t view_handle, uint32_t cursor, void *buffer,
	uint32_t capacity, uint32_t flags);
/* buffer is kernel memory; syscall wrappers must stage through user_copy. */
int device_discovery_view_capability_revalidate(process_t *process,
	cap_handle_t view_handle);
int64_t device_discovery_catalog_scan_syscall(process_t *process,
	cap_handle_t catalog_handle);
int64_t device_discovery_scan_next_syscall(process_t *process,
	cap_handle_t scan_handle, uintptr_t user_descriptor);
int64_t device_discovery_view_describe_syscall(process_t *process,
	cap_handle_t view_handle, uint64_t cursor, uintptr_t user_buffer,
	uint64_t capacity, uint64_t flags);
int64_t device_discovery_view_revalidate_syscall(process_t *process,
	cap_handle_t view_handle);
