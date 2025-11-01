#pragma once

#include <utils/guid.h>

#define EFIAPI __attribute__((ms_abi))

typedef void *efi_handle_t;
typedef uint64_t efi_status_t;

typedef struct {
	uint64_t signature;
	uint32_t revision;
	uint32_t header_size;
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
	efi_table_header_t hdr;

	void *unused0[2];

	efi_status_t(EFIAPI *allocate_pages)(enum efi_allocation_type_t type, enum efi_memory_type_t memory_type, uint64_t count, void **buffer);

	void *unused1;

	efi_status_t(EFIAPI *get_memory_map)(uint64_t *size, efi_memory_descriptor_t *map, uint64_t *map_key, uint64_t *descriptor_size, uint32_t *descriptor_version);
	efi_status_t(EFIAPI *allocate_pool)(enum efi_memory_type_t type, uint64_t size, void **buffer);

	void *unused2[18];

	efi_status_t(EFIAPI *exit)(efi_handle_t image_handle, efi_status_t status, uint64_t exit_data_size, void *exit_data);
	void *unused3;
	efi_status_t(EFIAPI *exit_boot_services)(efi_handle_t image_handle, uint64_t map_key);

	void *unused4[15];

	efi_status_t(EFIAPI *setmem)(void *buffer, uint64_t size, uint8_t value);

	void *unused5;
} efi_boot_services_t;

typedef struct {
	efi_table_header_t hdr;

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
	efi_table_header_t hdr;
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

//	efientry.c

efi_system_table_t *efi_acquire_system_table();
void efi_release_system_table(efi_system_table_t __maybe_unused *system_table);