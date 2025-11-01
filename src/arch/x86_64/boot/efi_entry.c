#include <efi/efi.h>

#include <utils/lock.h>
#include <utils/debug.h>

#include <elf.h>

static uint16_t __attribute__((section(".reloc"), used)) __relocTable[5] = {
		0, 0, 0xa, 0, 0};

static efi_system_table_t *efi_system_table = NULL;
static spinlock_t efi_system_table_lock = {0};

extern char __image_base;

extern status_t kernel_main(efi_handle_t image_handle,
														efi_system_table_t *system_table);

static void relocate_kernel() {
	uintptr_t image_base = 0;
	Elf64_Rela *rela = NULL;

	__asm__ volatile("leaq __image_base(%%rip), %0" : "=r"(image_base));
	__asm__ volatile("leaq _rela(%%rip), %0" : "=r"(rela));

	for(uint32_t i = 0; ELF64_R_TYPE(rela[i].r_info) != R_X86_64_NONE; ++i) {
		if(ELF64_R_TYPE(rela[i].r_info) != R_X86_64_RELATIVE) continue;

		*(uintptr_t *)(image_base + rela[i].r_offset) += image_base;
	}
}

EFIAPI
status_t kernel_entry(efi_handle_t image_handle,
											efi_system_table_t *system_table) {
	relocate_kernel();

	efi_system_table = system_table;

	return kernel_main(image_handle, system_table);
}

efi_system_table_t *efi_acquire_system_table() {
	spinlock_acquire(&efi_system_table_lock);

	return efi_system_table;
}

void efi_release_system_table(efi_system_table_t __maybe_unused *system_table) {
	assert(system_table == efi_system_table);

	spinlock_release(&efi_system_table_lock);
}