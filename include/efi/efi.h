#pragma once

#include <utils/guid.h>

#define EFIAPI __attribute__((ms_abi))

typedef void *efi_handle_t;
typedef uint64_t efi_status_t;

#ifdef __x86_64__
//	!!该地址为物理地址!!
#define EFI_ASCII_LOAD_OPTION_ADDR (0x7800)
#endif
#define EFI_ASCII_LOAD_OPTION_MAX_SIZE (0x800)

#define EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL (1u << 0)
#define EFI_OPEN_PROTOCOL_GET_PROTOCOL (1u << 1)
#define EFI_OPEN_PROTOCOL_TEST_PROTOCOL (1u << 2)
#define EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER (1u << 3)
#define EFI_OPEN_PROTOCOL_BY_DRIVER (1u << 4)
#define EFI_OPEN_PROTOCOL_EXCLUSIVE (1u << 5)

#define __EFI_MAKE_WARN(a) (a)
#define __EFI_MAKE_ERR(a) (0x8000000000000000 | a)
#define EFI_ERROR(a) (((efi_status_t)a) < 0)

#define EFI_SUCCESS 0
#define EFI_LOAD_ERROR __EFI_MAKE_ERR(1)
#define EFI_INVALID_PARAMETER __EFI_MAKE_ERR(2)
#define EFI_UNSUPPORTED __EFI_MAKE_ERR(3)
#define EFI_BAD_BUFFER_SIZE __EFI_MAKE_ERR(4)
#define EFI_BUFFER_TOO_SMALL __EFI_MAKE_ERR(5)
#define EFI_NOT_READY __EFI_MAKE_ERR(6)
#define EFI_DEVICE_ERROR __EFI_MAKE_ERR(7)
#define EFI_WRITE_PROTECTED __EFI_MAKE_ERR(8)
#define EFI_OUT_OF_RESOURCES __EFI_MAKE_ERR(9)
#define EFI_VOLUME_CORRUPTED __EFI_MAKE_ERR(10)
#define EFI_VOLUME_FULL __EFI_MAKE_ERR(11)
#define EFI_NO_MEDIA __EFI_MAKE_ERR(12)
#define EFI_MEDIA_CHANGED __EFI_MAKE_ERR(13)
#define EFI_NOT_FOUND __EFI_MAKE_ERR(14)
#define EFI_ACCESS_DENIED __EFI_MAKE_ERR(15)
#define EFI_NO_RESPONSE __EFI_MAKE_ERR(16)
#define EFI_NO_MAPPING __EFI_MAKE_ERR(17)
#define EFI_TIMEOUT __EFI_MAKE_ERR(18)
#define EFI_NOT_STARTED __EFI_MAKE_ERR(19)
#define EFI_ALREADY_STARTED __EFI_MAKE_ERR(20)
#define EFI_ABORTED __EFI_MAKE_ERR(21)
#define EFI_ICMP_ERROR __EFI_MAKE_ERR(22)
#define EFI_TFTP_ERROR __EFI_MAKE_ERR(23)
#define EFI_PROTOCOL_ERROR __EFI_MAKE_ERR(24)
#define EFI_INCOMPATIBLE_VERSION __EFI_MAKE_ERR(25)
#define EFI_SECURITY_VIOLATION __EFI_MAKE_ERR(26)
#define EFI_CRC_ERROR __EFI_MAKE_ERR(27)
#define EFI_END_OF_MEDIA __EFI_MAKE_ERR(28)
#define EFI_END_OF_FILE __EFI_MAKE_ERR(31)
#define EFI_INVALID_LANGUAGE __EFI_MAKE_ERR(32)
#define EFI_COMPROMISED_DATA __EFI_MAKE_ERR(33)
#define EFI_IP_ADDRESS_CONFLICT __EFI_MAKE_ERR(34)
#define EFI_HTTP_ERROR __EFI_MAKE_ERR(35)

#define EFI_WARN_UNKOWN_GLYPH __EFI_MAKE_WARN(1)
#define EFI_WARN_UNKNOWN_GLYPH __EFI_MAKE_WARN(1)
#define EFI_WARN_DELETE_FAILURE __EFI_MAKE_WARN(2)
#define EFI_WARN_WRITE_FAILURE __EFI_MAKE_WARN(3)
#define EFI_WARN_BUFFER_TOO_SMALL __EFI_MAKE_WARN(4)
#define EFI_WARN_STALE_DATA __EFI_MAKE_WARN(5)
#define EFI_WARN_FILE_SYSTEM __EFI_MAKE_WARN(6)
#define EFI_WARN_RESET_REQUIRED __EFI_MAKE_WARN(7)

typedef struct {
	uint64_t signature;
	uint32_t revision;
	uint32_t table_size;
	uint32_t crc32;
	uint32_t reserved;
} efi_table_header_t;

enum efi_allocation_type_t {
	EfiAllocateAnyPages,
	EfiAllocateMaxAddress,
	EfiAllocateAddress,
	EfiMaxAllocateType
};

enum efi_memory_type_t {
	EfiReservedMemoryType,
	EfiLoaderCode,
	EfiLoaderData,
	EfiBootServicesCode,
	EfiBootServicesData,
	EfiRuntimeServicesCode,
	EfiRuntimeServicesData,
	EfiConventionalMemory,
	EfiUnusableMemory,
	EfiACPIReclaimMemory,
	EfiACPIMemoryNVS,
	EfiMemoryMappedIO,
	EfiMemoryMappedIOPortSpace,
	EfiPalCode,
	EfiPersistentMemory,
	EfiMaxMemoryType
};

typedef struct {
	uint32_t type;
	uint32_t pad;
	uint64_t physical_start;
	uint64_t virtual_start;
	uint64_t number_of_pages;
	uint64_t attribute;

	uint64_t reserved;
} efi_memory_descriptor_t;

typedef struct {
	efi_table_header_t header;

	void *unused0[2];

	efi_status_t(EFIAPI *allocate_pages)(enum efi_allocation_type_t type, enum efi_memory_type_t memory_type, uint64_t count, void **buffer);

	void *unused1;

	efi_status_t(EFIAPI *get_memory_map)(uint64_t *size, efi_memory_descriptor_t *map, uint64_t *map_key, uint64_t *descriptor_size, uint32_t *descriptor_version);
	efi_status_t(EFIAPI *allocate_pool)(enum efi_memory_type_t type, uint64_t size, void **buffer);

	void *unused2[18];

	efi_status_t(EFIAPI *exit)(efi_handle_t image_handle, efi_status_t status, uint64_t exit_data_size, void *exit_data);
	void *unused3;
	efi_status_t(EFIAPI *exit_boot_services)(efi_handle_t image_handle, uint64_t map_key);

	void *unused5[5];
	efi_status_t(EFIAPI *open_protocol)(efi_handle_t handle,
																			guid_t *protocol_guid, void **interface,
																			efi_handle_t agent_handle,
																			efi_handle_t controller_handle,
																			uint32_t attributes);
	void *unused6[4];
	efi_status_t(EFIAPI *locate_protocol)(guid_t *protocol_guid,
																				void *registration, void **interface);
	void *unused7[4];

	efi_status_t(EFIAPI *setmem)(void *buffer, uint64_t size, uint8_t value);

	void *unused8;
} efi_boot_services_t;

typedef struct {
	efi_table_header_t header;

	void *unused0[4];
	efi_status_t(EFIAPI *set_virtual_address_map)(uint64_t mmap_size,
																								uint64_t desc_size,
																								uint32_t desc_version,
																								efi_memory_descriptor_t *mmap);

	void *unused1[9];
} efi_runtime_services_t;

typedef struct {
	guid_t guid;
	void *table;
} efi_configuration_table_t;

typedef struct {
	efi_table_header_t header;
	const char16_t *firmware_vendor;
	uint32_t firmware_revision;

	void *conout_handle;
	void *conout;

	void *conin_handle;
	void *conin;

	void *stderr_handle;
	void *stderr;

	efi_runtime_services_t *runtime_services;
	efi_boot_services_t *boot_services;

	uint64_t number_of_configuration_table;
	efi_configuration_table_t *configuration_tables;
} efi_system_table_t;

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

#define EFI_ACPI_1_TABLE_GUID                                                  \
	{0xeb9d2d30, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}}
#define EFI_ACPI_2_TABLE_GUID                                                  \
	{0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}}

typedef enum {
	EfiPixelBGR,
	EfiPixelRGB,
	EfiPixelBitMask,
	EfiPixelBltOnly,
	EfiPixelFormatMax
} efi_graphics_pixel_format_enum_t;

typedef struct {
	uint32_t red;
	uint32_t green;
	uint32_t blue;
	uint32_t reserved;
} efi_pixel_bitmask_t;

typedef struct {
	uint32_t version;
	uint32_t width;
	uint32_t height;
	efi_graphics_pixel_format_enum_t pixel_format;
	efi_pixel_bitmask_t pixel_bitmask;
	uint32_t actual_width;
} efi_gop_mode_info_t;

typedef struct {
	uint32_t max_mode_index;
	uint32_t current_mode_index;
	efi_gop_mode_info_t *info;
	size_t info_size;
	uintptr_t framebuffer_base;
	size_t framebuffer_size;
} efi_gop_mode_t;

typedef struct efi_graphics_output_protocol_t {
	efi_status_t(EFIAPI *query_mode)(struct efi_graphics_output_protocol_t *this,
																	 uint32_t mode_index, size_t *info_size,
																	 efi_gop_mode_info_t **info);
	efi_status_t(EFIAPI *set_mode)(struct efi_graphics_output_protocol_t *this,
																 uint32_t mode_index);
	uintptr_t blt;
	efi_gop_mode_t *current_mode;
} efi_graphics_output_protocol_t;

#define EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID                                      \
	{0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}}

//	efientry.c

#define EFI_MAIN_FB_AVAILABLE BIT(0)
#define EFI_MAIN_FB_BGR BIT(1)

typedef struct {
	uint32_t flags;

	//	width和actual_width的差别
	//	比如遇到1366x768时 实际显示屏宽度(actual_width)为1376
	//  但我们只应使用前1366(width)个像素
	//	多出来的一些像素是冗余 用来保证屏幕质量的(唉历史遗留)

	uint32_t width;
	uint32_t actual_width;
	uint32_t height;

	uintptr_t framebuffer_base;
} efi_main_framebuffer_t;

//	当时写这两个函数的时候是考虑到uefi
// spec提到runtimeservice的函数不能被多个核心同时执行
efi_system_table_t *efi_acquire_system_table();
void efi_release_system_table(efi_system_table_t __maybe_unused *system_table);

efi_handle_t efi_get_image_handle();

efi_main_framebuffer_t *efi_get_main_framebuffer();
