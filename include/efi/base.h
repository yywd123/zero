#pragma once

#include <utils/guid.h>

#define EFIAPI __attribute__((ms_abi))

typedef void *efi_handle_t;
typedef void *efi_event_t;
typedef uint64_t efi_status_t;

#define EFI_SYSTEM_TABLE_SIGNATURE 0x5453595320494249ULL
#define EFI_BOOT_SERVICES_SIGNATURE 0x56524553544f4f42ULL
#define EFI_RUNTIME_SERVICES_SIGNATURE 0x56524553544e5552ULL

#define EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL (1u << 0)
#define EFI_OPEN_PROTOCOL_GET_PROTOCOL (1u << 1)
#define EFI_OPEN_PROTOCOL_TEST_PROTOCOL (1u << 2)
#define EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER (1u << 3)
#define EFI_OPEN_PROTOCOL_BY_DRIVER (1u << 4)
#define EFI_OPEN_PROTOCOL_EXCLUSIVE (1u << 5)

#define __EFI_MAKE_WARN(a) (a)
#define __EFI_MAKE_ERR(a) (BIT(63) | a)
#define EFI_ERROR(a) (((efi_status_t)a) & BIT(63))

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

/* UEFI memory descriptor attribute bit: the range survives ExitBootServices. */
#define EFI_MEMORY_RUNTIME BIT(63)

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

	efi_status_t(EFIAPI *free_pages)(void *buffer, uint64_t count);

	efi_status_t(EFIAPI *get_memory_map)(uint64_t *size, efi_memory_descriptor_t *map, uint64_t *map_key, uint64_t *descriptor_size, uint32_t *descriptor_version);
	efi_status_t(EFIAPI *allocate_pool)(enum efi_memory_type_t type, uint64_t size, void **buffer);
	efi_status_t(EFIAPI *free_pool)(void *buffer);

	/* CreateEvent..CheckEvent（6 项：8..13，保留占位） */
	void *unused2a[6];
	/* InstallProtocolInterface(Handle*, Guid*, InterfaceType, Interface) */
	efi_status_t(EFIAPI *install_protocol_interface)(efi_handle_t *handle,
																			guid_t *protocol_guid, uint32_t interface_type,
																			void *interface);
	/* Reinstall/Uninstall/HandleProtocol/Reserved/RegisterProtocolNotify/LocateHandle（6 项：15..20） */
	void *unused2c[6];
	/* LocateDevicePath(Protocol, DevicePath, Device) —— 找实现了某协议的设备句柄。 */
	efi_status_t(EFIAPI *locate_device_path)(guid_t *protocol_guid,
																			void **device_path,
																			efi_handle_t *device);
	/* InstallConfigurationTable（1 项，22） */
	void *unused2d;
	/* LoadImage(BootPolicy, Parent, DevicePath, SourceBuffer, SourceSize, Image*) */
	efi_status_t(EFIAPI *load_image)(uint8_t boot_policy,
																			efi_handle_t parent_image_handle, void *device_path,
																			void *source_buffer, size_t source_size,
																			efi_handle_t *image_handle);
	/* StartImage(Image, ExitDataSize*, ExitData**) */
	efi_status_t(EFIAPI *start_image)(efi_handle_t image_handle,
																			size_t *exit_data_size, char16_t **exit_data);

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

#define EFI_SIMPLE_TEXT_INPUT_PROTOCOL_GUID                                    \
	{0x387477c1, 0x69c7, 0x11d2, {0x8e, 0x39, 0x0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}

typedef struct {
	uint16_t scan_code;
	char16_t unicode_char;
} efi_input_key_t;

typedef struct efi_simple_text_input_protocol_t {
	efi_status_t(EFIAPI *reset)(struct efi_simple_text_input_protocol_t *this,
															bool extended_verification);

	efi_status_t(EFIAPI *read_key)(struct efi_simple_text_input_protocol_t *this,
																 bool wait,
																 efi_input_key_t *key);

	efi_event_t key_event;
} efi_simple_text_input_protocol_t;

#define EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL_GUID                                   \
	{0x387477c2, 0x69c7, 0x11d2, {0x8e, 0x39, 0x0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}

typedef struct {
	int32_t max_mode;
	int32_t mode;
	int32_t attribute;
	int32_t cursor_column;
	int32_t cursor_row;
	bool cursor_visible;
} efi_simple_text_output_mode_t;

typedef struct efi_simple_text_output_protocol_t {
	efi_status_t(EFIAPI *reset)(struct efi_simple_text_output_protocol_t *this,
															bool extended_verification);

	efi_status_t(EFIAPI *output_string)(
			struct efi_simple_text_output_protocol_t *this, char16_t *string);

	efi_status_t(EFIAPI *test_string)(
			struct efi_simple_text_output_protocol_t *this, char16_t *string);

	efi_status_t(EFIAPI *query_mode)(
			struct efi_simple_text_output_protocol_t *this,
			size_t mode_number,
			size_t *columns,
			size_t *rows);

	efi_status_t(EFIAPI *set_mode)(struct efi_simple_text_output_protocol_t *this,
																 size_t mode_number);

	efi_status_t(EFIAPI *set_attribute)(
			struct efi_simple_text_output_protocol_t *this, size_t attribute);

	efi_status_t(EFIAPI *clear_screen)(
			struct efi_simple_text_output_protocol_t *this);

	efi_status_t(EFIAPI *set_cursor_position)(
			struct efi_simple_text_output_protocol_t *this,
			size_t column,
			size_t row);

	efi_status_t(EFIAPI *enable_cursor)(
			struct efi_simple_text_output_protocol_t *this, bool enable);

	efi_simple_text_output_mode_t *mode;
} efi_simple_text_output_protocol_t;

typedef struct {
	efi_table_header_t header;
	const char16_t *firmware_vendor;
	uint32_t firmware_revision;

	efi_handle_t conin_handle;
	efi_simple_text_input_protocol_t *conin;

	efi_handle_t conout_handle;
	efi_simple_text_output_protocol_t *conout;

	efi_handle_t stderr_handle;
	efi_simple_text_output_protocol_t *stderr;

	efi_runtime_services_t *runtime_services;
	efi_boot_services_t *boot_services;

	uint64_t conf_table_nentries;
	efi_configuration_table_t *conf_tables;
} efi_system_table_t;
