#include <light-efi/efi.hpp>
#include <elf.h>

#include <zero/arch/processor.hpp>
#include <zero/arch/paging.hpp>
#include <zero/mm/page_allocator.hpp>

#include <drivers/efi/gop.hpp>

#include <drivers/acpi/acpi.hpp>
#include <zero/arch/apic.hpp>
#include <drivers/acpi/hpet.hpp>

#include <video/framebuffer.hpp>
#include <video/fbcon.hpp>

uint16_t __attribute__((section(".reloc"))) __relocTable[5] = {0, 0, 0xa, 0, 0};

static LightEfi::Status relocateImage() {
	uintptr_t imageBase = 0;
	Elf64_Rela *rela = nullptr;
	getAddressFromSymbol(imageBase, "_imageBase");
	getAddressFromSymbol(rela, "_rela");

	if(rela == nullptr) return EFI_LOAD_ERROR;

	for(uint32_t i = 0; ELF64_R_TYPE(rela[i].r_info) != R_X86_64_NONE; ++i) {
		if(ELF64_R_TYPE(rela[i].r_info) == R_X86_64_RELATIVE)
			*(uintptr_t *)(imageBase + rela[i].r_offset) += imageBase;
	}

	return EFI_SUCCESS;
}

extern "C" EFIAPI LightEfi::Status _start(LightEfi::Handle imageHandle, LightEfi::SystemTable *systemTable) {
	if(relocateImage() != EFI_SUCCESS) {
		systemTable->stdout->outputString(systemTable->stdout, u"fatal: unable to relocate the image\n");
		return EFI_LOAD_ERROR;
	}

	Drivers::Efi::GOP::enableIfAvaliable(systemTable);
	Video::FbConsole::updateSize();

	__debug {
		uintptr_t imageBase = 0;
		getAddressFromSymbol(imageBase, "_imageBase");
		printf("kernel base: %p\n", imageBase);
	}

	systemTable->bootServices->exitBootServices(imageHandle, Memory::PageAllocator::initialize(systemTable));

	Arch::Processor::initializeProcessor();
	Arch::Paging::initialize();

	Drivers::Acpi::initialize(systemTable->configurationTables);
	Drivers::Acpi::Hpet::initialize();
	Arch::Apic::initialize();

	printf("Welcome to zero, Ciallo~(< ^w<)~*\n");
	printf("Build on %s %s\n", __DATE__, __TIME__);

	Arch::Apic::enableTimer();

	loop;
}