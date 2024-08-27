#include <efi.h>

#include <mm/page_allocator.h>
#include <mm/paging.h>
#include <mm/heap.h>

#include <drv/acpi.h>
#include <drv/hpet.h>

#include <arch/processor.h>

#include <utils/memutils.h>

#include <elf.h>

uint16_t __attribute__((section(".reloc"))) __relocTable[5] = {0, 0, 0xa, 0, 0};

extern char _image_base;
extern Elf64_Rela _rela;

static void relocate_kernel() {
	uintptr_t image_base = (uintptr_t)&_image_base;
	Elf64_Rela *rela = &_rela;

	for(uint32_t i = 0; ELF64_R_TYPE(rela[i].r_info) != R_X86_64_NONE; ++i) {
		if(ELF64_R_TYPE(rela[i].r_info) != R_X86_64_RELATIVE)
			continue;

		*(uintptr_t *)(image_base + rela[i].r_offset) += image_base;
	}
}

void *efi_get_vendor_table(efi_system_table *system_table, guid_t vendor) {
	for(uint64_t i = 0; i < system_table->number_of_configuration_table; ++i) {
		if(memcmp(&system_table->configuration_tables[i].guid, &vendor, sizeof(guid_t)) == 0)
			return system_table->configuration_tables[i].table;
	}

	return NULL;
}

EFIAPI
status_t _start(efi_handle_t image_handle, efi_system_table *system_table) {
	relocate_kernel();

	mm_pallocator_init(image_handle, system_table);
	mm_paging_init();
	mm_heap_init();

	guid_t acpiv1 = EFI_ACPI_1_TABLE_GUID;
	guid_t acpiv2 = EFI_ACPI_2_TABLE_GUID;
	acpi_init(efi_get_vendor_table(system_table, acpiv1),
						efi_get_vendor_table(system_table, acpiv2));

	hpet_init();

	__early_panic(0x11223344, 0x55667788);

	while(1);
}