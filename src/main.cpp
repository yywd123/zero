#include <light-efi/efi.hpp>
#include <elf.h>

#include <drivers/efi/gopFramebuffer.hpp>
#include <video/framebuffer.hpp>
#include <utils/logger.hpp>

#include <zero/arch/processor.hpp>

uint16_t __attribute__((section(".reloc"))) __relocTable[5] = {0, 0, 0xa, 0, 0};

using namespace LightEfi;

static __attr(__noinline__) void __breakpoint() {
	while(1)
		;
}

static Status relocateImage(SystemTable *systemTable) {
	uintptr_t imageBase = 0;
	Elf64_Rela *rela = nullptr;
	getAddressFromSymbol(imageBase, "_imageBase");
	getAddressFromSymbol(rela, "_rela");

	imageBase -= 0x1000;

	if(rela == nullptr) return EFI_LOAD_ERROR;

	for(uint32_t i = 0; ELF64_R_TYPE(rela[i].r_info) != R_X86_64_NONE; ++i) {
		if(ELF64_R_TYPE(rela[i].r_info) == R_X86_64_RELATIVE)
			*(uintptr_t *)(imageBase + rela[i].r_offset) += imageBase;
	}

	systemTable->stdout->outputString(systemTable->stdout, u"imageBase: 0x");

	char16_t buf[9] = {0};
	for(uint8_t j = 8; j != 0; --j) {
		buf[j - 1] = "0123456789abcdef"[imageBase & 0xf];
		imageBase >>= 4;
	}
	systemTable->stdout->outputString(systemTable->stdout, (const char16_t *)buf);

#ifndef NDEBUG
	systemTable->stdout->outputString(systemTable->stdout, u"\r\nwaiting for debugger...");

	__breakpoint();
#endif

	return EFI_SUCCESS;
}

extern "C" EFIAPI Status _start(Handle imageHandle, SystemTable *systemTable) {
	if(relocateImage(systemTable) != EFI_SUCCESS) {
		systemTable->stdout->outputString(systemTable->stdout,
																			u"fatal: unable to relocate the image\n");
		systemTable->bootServices->exit(imageHandle, EFI_LOAD_ERROR, 0, nullptr);
	}

	Drivers::Efi::GopFb::enableIfAvaliable(systemTable);
	Video::FbConsole::updateSize();

	Arch::initializeProcessor();

	// Video::FbConsole::print("qwq\nawa\n12345678123456781234567812345678\n\ttab1\n\t\ttab2\n\t\t\ttab3\n\t\t\t\ttab4");
	Utils::Logger::log(LogLevel::INFO, "this is logger");
	// uint64_t i = 0;
	// while(1) {
	// 	Video::FbConsole::print(' ' + (i % 0x5f));
	// 	++i;
	// }

	while(1)
		;

	return 0;
}