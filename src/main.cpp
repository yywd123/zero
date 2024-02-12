#include <light-efi/efi.hpp>
#include <elf.h>

#include <zero/arch/processor.hpp>
#include <zero/arch/paging.hpp>
#include <zero/arch/apic.hpp>

#include <zero/mm/page_allocator.hpp>

#include <zero/task/scheduler.hpp>

#include <drivers/efi/gop.hpp>
#include <drivers/acpi/acpi.hpp>
#include <drivers/acpi/hpet.hpp>
#include <drivers/pci/pci.hpp>

#include <video/framebuffer.hpp>
#include <video/fbcon.hpp>
#include <video/ascii_renderer.hpp>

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

extern "C" void rtl8169QueryRxData();

extern "C" EFIAPI LightEfi::Status _start(LightEfi::Handle imageHandle, LightEfi::SystemTable *systemTable) {
	if(relocateImage() != EFI_SUCCESS) {
		systemTable->stdout->outputString(systemTable->stdout, u"fatal: unable to relocate the image\n");
		return EFI_LOAD_ERROR;
	}

	Drivers::Efi::GOP::enableIfAvaliable(systemTable);
	Video::AsciiRenderer::initialize();

	klogi("fb: using %dx%d resolution\n", Video::Framebuffer::getWidth(), Video::Framebuffer::getHeight());
	klogi("fbcon: using %dx%d console\n", Video::FbConsole::getMaxColumn(), Video::FbConsole::getMaxRow());

	__debug {
		uintptr_t imageBase = 0;
		getAddressFromSymbol(imageBase, "_imageBase");
		klogd("kernel base: %p\n", imageBase);

		while(!__continue)
			;
	}

	systemTable->bootServices->exitBootServices(imageHandle, Memory::PageAllocator::initialize(systemTable));
	Drivers::Efi::GOP::allocateBackbuffer();

	Arch::Processor::initialize();
	Arch::Paging::initialize();

	Drivers::Acpi::initialize(systemTable->configurationTables);
	Drivers::Acpi::Hpet::initialize();
	Arch::Apic::initialize();

	Drivers::Pci::initialize();

	printf("Welcome to zero, \033[0;1;38;2;72;46;55;48;5;7mCiallo~\033[0;38;2;255;174;147;48;2;212;112;104m(< ^w<)~*\033[m\n");
	printf("Build on %s %s\n", __DATE__, __TIME__);

	*(uint32_t *)0x7c00 = 0x0d000721;
	*Arch::Paging::getPageDirectory(0xffff800000007c00 >> PAGE_2MSHIFT) = PAGE_P | PAGE_RW | BIT(7);
	klogi("value is %08x\n", *(uint32_t *)(0xffff800000007c00));

	loop {
		rtl8169QueryRxData();
	}

	loop;
}