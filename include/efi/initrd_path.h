#pragma once

#include <efi/protocols.h>

/*
 * Linux initrd media 设备路径：vendor 节点（GUID=LINUX_EFI_INITRD_MEDIA_GUID）+ 结束节点。
 * 共 24 字节，布局是 UEFI 规范固定值，boot_env 与 host 测试共用这一份构造，
 * 避免"路径写错一个字节 → locate_device_path 找不到 provider"这种难查的失败。
 *
 * 返回写入的字节数；buffer 不足返回 0。
 */
static inline size_t efi_initrd_media_path(void *buffer, size_t bytes) {
	size_t needed = sizeof(efi_device_path_vendor_t) + sizeof(efi_device_path_header_t);
	if(!buffer || bytes < needed) return 0;
	uint8_t *out = buffer;
	for(size_t i = 0; i < needed; i++) out[i] = 0;
	efi_device_path_vendor_t *vendor = (efi_device_path_vendor_t *)out;
	vendor->header.type = EFI_DEVICE_PATH_TYPE_MEDIA;
	vendor->header.sub_type = EFI_DEVICE_PATH_SUBTYPE_MEDIA_VENDOR;
	vendor->header.length[0] = (uint8_t)sizeof(*vendor);
	vendor->header.length[1] = 0;
	vendor->vendor_guid = (guid_t)LINUX_EFI_INITRD_MEDIA_GUID;
	efi_device_path_header_t *end
		= (efi_device_path_header_t *)(out + sizeof(*vendor));
	end->type = EFI_DEVICE_PATH_TYPE_END;
	end->sub_type = EFI_DEVICE_PATH_SUBTYPE_END_ENTIRE;
	end->length[0] = (uint8_t)sizeof(*end);
	end->length[1] = 0;
	return needed;
}
