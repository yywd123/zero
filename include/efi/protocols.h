#pragma once

#include <efi/base.h>

#define EFI_LOADED_IMAGE_PROTOCOL_GUID                                         \
	{0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}

typedef struct {
	uint32_t revision;
	efi_handle_t parent_handle;
	efi_system_table_t *system_table;

	efi_handle_t device_handle;
	/*EFI_DEVICE_PATH_PROTOCOL*/ void *file_path;
	void *reserved;

	uint32_t load_options_size;
	void *load_options;

	void *image_base;
	uint64_t image_size;
	enum efi_memory_type_t code_mem_type;
	enum efi_memory_type_t data_mem_type;
	efi_status_t(EFIAPI *unload)(efi_handle_t image_handle);
} efi_loaded_image_protocol_t;

#define EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID                                   \
	{0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define EFI_FILE_MODE_READ 0x0000000000000001ULL
#define EFI_FILE_INFO_GUID                                                     \
	{0x09576e92, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}

typedef struct efi_file_protocol efi_file_protocol_t;

typedef struct efi_file_info_header {
	uint64_t size;
	uint64_t file_size;
	uint64_t physical_size;
} efi_file_info_header_t;

typedef struct efi_simple_file_system_protocol {
	uint64_t revision;
	efi_status_t(EFIAPI *open_volume)(
		struct efi_simple_file_system_protocol *this,
		efi_file_protocol_t **root);
} efi_simple_file_system_protocol_t;

struct efi_file_protocol {
	uint64_t revision;
	efi_status_t(EFIAPI *open)(efi_file_protocol_t *this,
		efi_file_protocol_t **new_handle, const char16_t *file_name,
		uint64_t open_mode, uint64_t attributes);
	efi_status_t(EFIAPI *close)(efi_file_protocol_t *this);
	void *delete_file;
	efi_status_t(EFIAPI *read)(efi_file_protocol_t *this, size_t *buffer_size,
		void *buffer);
	void *write;
	void *get_position;
	void *set_position;
	efi_status_t(EFIAPI *get_info)(efi_file_protocol_t *this,
		guid_t *information_type, size_t *buffer_size, void *buffer);
};

#define EFI_ACPI_1_TABLE_GUID                                                  \
	{0xeb9d2d30, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}}
#define EFI_ACPI_2_TABLE_GUID                                                  \
	{0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}}

/*
 * Device path：只声明够用的节点。Type/SubType/Length 是规范布局，
 * Length 覆盖节点头，节点之间按 Length 前进，0x7f/0xff 表示整条路径结束。
 */
#define EFI_DEVICE_PATH_TYPE_MEDIA 0x04
#define EFI_DEVICE_PATH_SUBTYPE_MEDIA_VENDOR 0x03
#define EFI_DEVICE_PATH_SUBTYPE_MEDIA_FILEPATH 0x04
#define EFI_DEVICE_PATH_TYPE_END 0x7f
#define EFI_DEVICE_PATH_SUBTYPE_END_ENTIRE 0xff

typedef struct {
	uint8_t type;
	uint8_t sub_type;
	uint8_t length[2];
} efi_device_path_header_t;

typedef struct {
	efi_device_path_header_t header;
	guid_t vendor_guid;
	/* 后面跟 vendor data，长度由 header.length 决定 */
} efi_device_path_vendor_t;

/*
 * LoadFile2：与 LoadFile 同签名，但规范明确它永不被 LoadImage 使用，
 * 只用来取"调用者点名的数据文件"（initrd 走这条）。
 * 使用前先用 BufferSize=0 查询：返回 EFI_BUFFER_TOO_SMALL 且带出真实长度。
 */
#define EFI_LOAD_FILE2_PROTOCOL_GUID                                           \
	{0x4006c0c1, 0xfcb3, 0x403e, {0x99, 0x6d, 0x4a, 0x6c, 0x87, 0x24, 0xe0, 0x6d}}

typedef struct efi_load_file2_protocol {
	efi_status_t(EFIAPI *load_file)(struct efi_load_file2_protocol *this,
		efi_device_path_header_t *file_path, uint8_t boot_policy,
		size_t *buffer_size, void *buffer);
} efi_load_file2_protocol_t;

/* GRUB / systemd-boot / iPXE 把 initrd 暴露在这条 vendor 设备路径上。 */
#define LINUX_EFI_INITRD_MEDIA_GUID                                            \
	{0x5568e427, 0x68fc, 0x4f3d, {0xac, 0x74, 0xca, 0x55, 0x52, 0x31, 0xcc, 0x68}}

#define EFI_DEVICE_PATH_PROTOCOL_GUID                                          \
	{0x09576e91, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
