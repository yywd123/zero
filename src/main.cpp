#include <elf.h>
#include <light-efi/efi.hpp>

uint16_t __attribute__((section(".reloc"))) __relocTable[5] = {0, 0, 0xa, 0, 0};

using namespace LightEfi;

static Status relocateImage() {
	uintptr_t imageBase = 0;
	Elf64_Rela *rela = nullptr;
	asm volatile("lea _imageBase(%%rip), %0"
							 : "=r"(imageBase));
	asm volatile("lea _rela(%%rip), %0"
							 : "=r"(rela));

	if(rela == nullptr) return EFI_LOAD_ERROR;

	for(uint32_t i = 0; ELF64_R_TYPE(rela[i].r_info) != R_X86_64_NONE; ++i) {
		if(ELF64_R_TYPE(rela[i].r_info) == R_X86_64_RELATIVE)
			*(uintptr_t *)(imageBase + rela[i].r_offset) += imageBase;
	}

	return EFI_SUCCESS;
}

extern "C" EFIAPI Status _start(Handle imageHandle, SystemTable *systemTable) {
	if(relocateImage() != EFI_SUCCESS) {
		systemTable->stdout->outputString(systemTable->stdout,
																			u"fatal: unable to relocate the image\n");
		systemTable->bootServices->exit(imageHandle, EFI_LOAD_ERROR, 0, nullptr);
	}

	return 0;
}