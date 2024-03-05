#include <video/framebuffer.hpp>

namespace zero::Video::Framebuffer {

static uint32_t fn() {
	klogf("framebuffer: placeholder function has been called");
	loop ASM("hlt");
}

static Device currentDevice{
		(Fn<void, uint32_t, uint32_t, Display::RGBColor>)fn,
		(Fn<void, uint32_t, uint32_t, uint32_t, uint32_t, Display::RGBColor>)fn,
		(Fn<void, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>)fn,
		fn,
		fn};

void useDevice(Device device) {
	currentDevice = device;
}

void drawPixel(uint32_t x, uint32_t y, Display::RGBColor color) {
	currentDevice.drawPixel(x, y, color);
}

void drawRect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, Display::RGBColor color) {
	currentDevice.drawRect(x, y, w, h, color);
}

void copyArea(uint32_t x1, uint32_t y1, uint32_t x2, uint32_t y2, uint32_t w, uint32_t h) {
	// klogi("copyArea: x1=%d, y1=%d, x2=%d, y2=%d, w=%d, h=%d", x1, y1, x2, y2, w, h);
	currentDevice.copyArea(x1, y1, x2, y2, w, h);
}

uint32_t getWidth() {
	return currentDevice.getWidth();
}

uint32_t getHeight() {
	return currentDevice.getHeight();
}

}	 // namespace zero::Video::Framebuffer