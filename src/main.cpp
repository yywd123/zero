#include <light-efi/efi.hpp>
#include <elf.h>

#include <zero/arch/processor.hpp>
#include <zero/arch/paging.hpp>
#include <zero/arch/apic.hpp>

#include <zero/mm/page_allocator.hpp>
#include <zero/mm/kalloc.hpp>

#include <zero/process/scheduler.hpp>

#include <drivers/efi/gop.hpp>
#include <drivers/acpi/acpi.hpp>
#include <drivers/acpi/hpet.hpp>
#include <drivers/pci/pci.hpp>

#include <video/framebuffer.hpp>
#include <video/fbcon.hpp>
#include <video/ascii_renderer.hpp>

#include <storage/disk.hpp>

#include <zero/display/utils/bmp.hpp>

uint16_t __attribute__((section(".reloc"))) __relocTable[5] = {0, 0, 0xa, 0, 0};

volatile bool __continue = true;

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
		systemTable->stdout->outputString(systemTable->stdout, u"fatal: unable to relocate the image");
		return EFI_LOAD_ERROR;
	}

	Drivers::Efi::GOP::enableIfAvaliable(systemTable);
	Video::AsciiRenderer::initialize();

	klogi("zero[%s] (build on %s %s)", KERNEL_VERSION, __DATE__, __TIME__);
	printf("Welcome to zero, \033[0;1;38;2;72;46;55;48;5;7mCiallo~\033[0;38;2;255;174;147;48;2;212;112;104m(< ^w<)~*\033[m\n");

	klogi("fb: using %dx%d resolution", Video::Framebuffer::getWidth(), Video::Framebuffer::getHeight());
	klogi("fbcon: using %dx%d console", Video::FbConsole::getMaxColumn(), Video::FbConsole::getMaxRow());

	__debug__ {
		uintptr_t imageBase = 0;
		getAddressFromSymbol(imageBase, "_imageBase");
		klogd("kernel base: %p", imageBase);

		while(!__continue)
			;
	}

	systemTable->bootServices->exitBootServices(imageHandle, Memory::PageAllocator::initialize(systemTable));
	Memory::KAlloc::initialize();
	Drivers::Efi::GOP::allocateBackbuffer();

	Arch::Processor::initialize();
	Arch::Paging::initialize();

	Drivers::Acpi::initialize(systemTable->configurationTables);
	Drivers::Acpi::Hpet::initialize();

	auto vendorLogo = static_cast<Display::Utils::Bitmap *>(Drivers::Acpi::getTable<Drivers::Acpi::Bgrt>("BGRT")->image);
	vendorLogo->display((Video::Framebuffer::getWidth() - vendorLogo->frameWidth) / 2, (Video::Framebuffer::getHeight() - vendorLogo->frameHeight) / 2.5, true);

	Arch::Apic::initialize();

	Drivers::Pci::initialize();

	Storage::listDisk();

	// Process::Scheduler::initialize();
	// Arch::Apic::enableTimer();

	loop;
}