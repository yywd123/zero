#include <efi/initrd_path.h>
#include <efi/load_file2.h>

#include <utils/math_helper.h>

/*
 * 与 environment.c 里的 SFS 来源并列的一条取字节路径。
 * 单独成 TU 是为了让 host 用例能用假的 boot services 直接测这段逻辑：
 * provider 缺失、尺寸越界、读回不一致三种失败都必须能被观察到。
 */
int efi_load_file2_capture(efi_boot_services_t *services,
		efi_handle_t image_handle, const efi_load_file2_allocator_t *allocator,
		size_t maximum_bytes, const void **out_bytes, size_t *out_length,
		uintptr_t *out_physical, uint64_t *out_page_count) {
	if(!services || !allocator || !allocator->allocate || !allocator->free
			|| !out_bytes || !out_length || !out_physical || !out_page_count
			|| maximum_bytes == 0)
		return -EINVAL;
	if(!services->locate_device_path || !services->open_protocol)
		return -ENODEV;
	uint8_t path[sizeof(efi_device_path_vendor_t)
		+ sizeof(efi_device_path_header_t)];
	if(efi_initrd_media_path(path, sizeof(path)) != sizeof(path)) return -EINVAL;
	efi_device_path_header_t *walk = (efi_device_path_header_t *)path;
	efi_handle_t device = NULL;
	guid_t file2_guid = EFI_LOAD_FILE2_PROTOCOL_GUID;
	efi_status_t status = services->locate_device_path(&file2_guid,
			(void **)&walk, &device);
	if(EFI_ERROR(status) || !device) return -ENODEV;
	efi_load_file2_protocol_t *file2 = NULL;
	status = services->open_protocol(device, &file2_guid, (void **)&file2,
			image_handle, NULL, EFI_OPEN_PROTOCOL_GET_PROTOCOL);
	if(EFI_ERROR(status) || !file2 || !file2->load_file) return -ENODEV;
	size_t length = 0;
	status = file2->load_file(file2, walk, 0, &length, NULL);
	if(status != EFI_BUFFER_TOO_SMALL || length == 0 || length > maximum_bytes)
		return -EINVAL;
	uint64_t page_count = math_roundup(length, MEM_4K) >> MEM_4KSHIFT;
	void *buffer = NULL;
	int allocated = allocator->allocate(allocator->context, page_count, &buffer);
	if(allocated != 0 || !buffer) return allocated != 0 ? allocated : -ENOMEM;
	size_t actual = length;
	status = file2->load_file(file2, walk, 0, &actual, buffer);
	if(EFI_ERROR(status) || actual != length) {
		allocator->free(allocator->context, buffer, page_count);
		return -EIO;
	}
	*out_bytes = buffer;
	*out_length = length;
	*out_physical = (uintptr_t)buffer;
	*out_page_count = page_count;
	return 0;
}
