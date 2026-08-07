#pragma once

#include <efi/base.h>

#include <boot/environment.h>

int efi_boot_env_begin(efi_handle_t image_handle,
	efi_system_table_t *system_table,
	uintptr_t linker_image_start, uintptr_t linker_image_end);

int efi_boot_memory_map_validate(const void *map, size_t descriptor_size,
	size_t entry_count, uint8_t physical_address_bits, size_t *bad_index);
int efi_boot_runtime_map_prepare(void *map, size_t descriptor_size,
	size_t entry_count, uint8_t physical_address_bits,
	uintptr_t direct_map_limit, size_t *bad_index);
