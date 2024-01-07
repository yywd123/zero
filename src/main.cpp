#include <light-efi/efi.hpp>
#include <elf.h>

#include <zero/arch/processor.hpp>
#include <zero/arch/smp.hpp>
#include <zero/arch/paging.hpp>
#include <zero/mm/pageAllocator.hpp>

#include <drivers/efi/gopFramebuffer.hpp>
#include <drivers/acpi/acpi.hpp>
#include <drivers/acpi/apic.hpp>
#include <drivers/acpi/hpet.hpp>

#include <video/framebuffer.hpp>

#include <utils/logger.hpp>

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

	Drivers::Efi::GopFb::enableIfAvaliable(systemTable);
	Video::FbConsole::updateSize();

#ifndef NDEBUG
	uintptr_t imageBase = 0;
	getAddressFromSymbol(imageBase, "_imageBase");
	Logger::log(LogLevel::DEBUG, "kernel base 0x@", imageBase);
#endif

	systemTable->bootServices->exitBootServices(imageHandle, Memory::PageAllocator::initialize(systemTable));

	Arch::Processor::initializeProcessor();
	Arch::Paging::initialize();

	Drivers::Acpi::initialize(systemTable->configurationTables);

	Logger::log(LogLevel::INFO, "@ processor cores up", (int)Arch::SMP::activeCores());

	Logger::log(LogLevel::INFO, "Welcome to zero, Ciallo~(< Ow<)^");
	Logger::log(LogLevel::INFO, "Build on @ @", __DATE__, __TIME__);

	// Drivers::Acpi::Apic::enableTimer();

	loop;
}