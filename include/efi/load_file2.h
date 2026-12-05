#pragma once

#include <efi/protocols.h>

/*
 * 分配器由 provider（boot_env 的 environment.c）注入：
 * Boot Services 分配只允许出现在 provider 内，这条边界由 check-boot-env-boundary 守住，
 * 所以本模块不直接调 allocate_pages / free_pages。
 */
typedef struct {
	int (*allocate)(void *context, uint64_t pages, void **out);
	void (*free)(void *context, void *address, uint64_t pages);
	void *context;
} efi_load_file2_allocator_t;

/*
 * 从 LoadFile2 provider 取一份数据文件（Linux initrd 约定）。
 * services 只用到 locate_device_path / open_protocol / allocate_pages / free_pages。
 * 成功返回 0 并把字节交给调用者（EfiLoaderData 页）；provider 不存在返回 -ENODEV，
 * 让调用者回退文件系统来源。
 */
int efi_load_file2_capture(efi_boot_services_t *services,
		efi_handle_t image_handle, const efi_load_file2_allocator_t *allocator,
		size_t maximum_bytes, const void **out_bytes, size_t *out_length,
		uintptr_t *out_physical, uint64_t *out_page_count);
