#include <drivers/efi/gopFramebuffer.hpp>
#include <video/framebuffer.hpp>

static LightEfi::Protocol::GopHandle *gopHandle = nullptr;

namespace zero::Drivers::Efi::GopFb {

static void drawPixel(uint32_t x, uint32_t y, Display::RGBColor color) {
	if(x >= gopHandle->currentMode->info->horizontalResolution || y >= gopHandle->currentMode->info->verticalResolution) return;
	((Display::RGBColor *)gopHandle->currentMode->frameBufferBase)[gopHandle->currentMode->info->horizontalResolution * y + x] = color;
}

static void parseBestResolutionFormEdid(LightEfi::Protocol::EdidInfo edid, uint32_t *w, uint32_t *h) {
	*w = edid[0x38] | ((uint32_t)(edid[0x3a] & 0xf0) << 4);
	*h = edid[0x3b] | ((uint32_t)(edid[0x3d] & 0xf0) << 4);
}

void enableIfAvaliable(LightEfi::SystemTable *systemTable) {
	uint32_t bestWidth = 1024;
	uint32_t bestHeight = 768;
	LightEfi::Protocol::EdidActiveHandle *edidHandle = nullptr;

	GUID edidGuid(EFI_EDID_ACTIVE_PROTOCOL_GUID);
	GUID gopGuid(EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID);

	if(systemTable->bootServices->locateProtocol(&edidGuid, nullptr, (void **)&edidHandle) == 0) {
		parseBestResolutionFormEdid(edidHandle->edid, &bestWidth, &bestHeight);
	}

	if(systemTable->bootServices->locateProtocol(&gopGuid, nullptr, (void **)&gopHandle) == 0) {
		if(gopHandle->currentMode->info->horizontalResolution >= bestWidth
			 || gopHandle->currentMode->info->verticalResolution >= bestHeight) goto ok;
		_iter(gopHandle->currentMode->maxModeIndex) {
			uint64_t size = 0;
			LightEfi::Protocol::GopModeInformation *mode = nullptr;
			gopHandle->queryMode(i, &size, &mode);

			if(mode->horizontalResolution == bestWidth && mode->verticalResolution == bestHeight) {
				gopHandle->setMode(i);
				break;
			}
		}
	} else {
		return;
	}

ok:

	Video::Framebuffer::setProvider(Display::FramebufferProvider{
			.drawPixel = drawPixel,
			.drawRect = ([](uint32_t x, uint32_t y, uint32_t w, uint32_t h, Display::RGBColor color) {
				if(w == 0 || h == 0) return;
				__iter(y1, h) {
					__iter(x1, w) {
						drawPixel(x + x1, y + y1, color);
					}
				}
			}),
			.copyArea = ([](uint32_t x1, uint32_t y1, uint32_t x2, uint32_t y2, uint32_t w, uint32_t h) {
				if(((x1 == x2 && y1 == y2) || (w == 0 || h == 0))) return;
				uint32_t *pixelData = (uint32_t *)gopHandle->currentMode->frameBufferBase;
				uint32_t fbWidth = gopHandle->currentMode->info->horizontalResolution;
				uint32_t fbHeight = gopHandle->currentMode->info->verticalResolution;

				for(uint32_t i = 0; i < h; ++i) {
					for(uint32_t j = 0; j < w; ++j) {
						if(x1 + j < fbWidth && y1 + i < fbHeight && x2 + j < fbWidth && y2 + i < fbHeight)
							drawPixel(x2 + j, y2 + i, pixelData[(y1 + i) * fbWidth + x1 + j]);
					}
				}
			}),
			.getWidth = ([]() {
				return gopHandle->currentMode->info->horizontalResolution;
			}),
			.getHeight = ([]() {
				return gopHandle->currentMode->info->verticalResolution;
			})});

	Video::Framebuffer::drawRect(0, 0, Video::Framebuffer::getWidth(), Video::Framebuffer::getHeight(), 0);
}

}	 // namespace zero::Drivers::Efi::GopFb
