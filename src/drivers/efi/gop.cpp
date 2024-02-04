#include <drivers/efi/gop.hpp>

#include <video/framebuffer.hpp>

#include <zero/mm/page_allocator.hpp>

static LightEfi::Protocol::GopHandle *gopHandle = nullptr;
static Display::RGBColor *backBuffer = nullptr;

namespace zero::Drivers::Efi::GOP {

static void drawPixel(uint32_t x, uint32_t y, Display::RGBColor color) {
	if(x >= gopHandle->currentMode->info->pixelsPerScanLine || y >= gopHandle->currentMode->info->verticalResolution) return;
	((Display::RGBColor *)gopHandle->currentMode->frameBufferBase)[gopHandle->currentMode->info->pixelsPerScanLine * y + x] = color;
}

static void drawRect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, Display::RGBColor color) {
	if(w == 0 || h == 0) return;
	__iter(y1, h) {
		__iter(x1, w) {
			drawPixel(x + x1, y + y1, color);
		}
	}
}

static void copyArea(uint32_t x1, uint32_t y1, uint32_t x2, uint32_t y2, uint32_t w, uint32_t h) {
	if(((x1 == x2 && y1 == y2) || (w == 0 || h == 0))) return;
	uint32_t *pixelData = (uint32_t *)gopHandle->currentMode->frameBufferBase;
	uint32_t fbWidth = gopHandle->currentMode->info->pixelsPerScanLine;
	uint32_t fbHeight = gopHandle->currentMode->info->verticalResolution;

	for(uint32_t i = 0; i < h; ++i) {
		for(uint32_t j = 0; j < w; ++j) {
			if(x1 + j < fbWidth && y1 + i < fbHeight && x2 + j < fbWidth && y2 + i < fbHeight)
				backBuffer[i * w + j] = pixelData[(y1 + i) * fbWidth + x1 + j];
		}
	}

	for(uint32_t i = 0; i < h; ++i) {
		for(uint32_t j = 0; j < w; ++j) {
			if(x1 + j < fbWidth && y1 + i < fbHeight && x2 + j < fbWidth && y2 + i < fbHeight)
				drawPixel(x2 + j, y2 + i, backBuffer[i * w + j]);
		}
	}
}

static uint32_t getWidth() {
	return gopHandle->currentMode->info->pixelsPerScanLine;
}

static uint32_t getHeight() {
	return gopHandle->currentMode->info->verticalResolution;
}

void enableIfAvaliable(LightEfi::SystemTable *systemTable) {
	Guid gopGuid(EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID);

	if(systemTable->bootServices->locateProtocol(&gopGuid, nullptr, (void **)&gopHandle) == 0) {
		if(getWidth() < 1024 && getHeight() < 768) {
			uint64_t tmp = 0;
			_iter(gopHandle->currentMode->maxModeIndex) {
				LightEfi::Protocol::GopModeInformation *mode = nullptr;
				gopHandle->queryMode(i, &tmp, &mode);

				if(mode->horizontalResolution == 1024 && mode->verticalResolution == 768) {
					gopHandle->setMode(i);
					break;
				}
			}

			systemTable->bootServices->allocatePages(LightEfi::Memory::AllocationType::AllocateAnyPages, LightEfi::Memory::Type::BootServicesData, ALIGN_4KPAGE(gopHandle->currentMode->frameBufferSize), (void **)&backBuffer);
		}

		Video::Framebuffer::useDevice(Video::Framebuffer::Device{
				.drawPixel = drawPixel,
				.drawRect = drawRect,
				.copyArea = copyArea,
				.getWidth = getWidth,
				.getHeight = getHeight,
				.extension = nullptr});

		Video::Framebuffer::drawRect(0, 0, Video::Framebuffer::getWidth(), Video::Framebuffer::getHeight(), 0);
	}
}

void allocateBackbuffer() {
	backBuffer = (uint32_t *)Memory::PageAllocator::alloc4KPages(ALIGN_4KPAGE(gopHandle->currentMode->frameBufferSize));
}

void freeBackbuffer() {
	Memory::PageAllocator::freePages(backBuffer, ALIGN_4KPAGE(gopHandle->currentMode->frameBufferSize));
	backBuffer = nullptr;
}

}	 // namespace zero::Drivers::Efi::GOP
