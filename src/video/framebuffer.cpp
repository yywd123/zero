#include <video/framebuffer.hpp>

static Display::FramebufferProvider provider{
		([](uint32_t, uint32_t, Display::RGBColor) {}),
		([](uint32_t, uint32_t, uint32_t, uint32_t, Display::RGBColor) {}),
		([](uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}),
		([]() { return 0u; }),
		([]() { return 0u; }),
};

namespace zero::Video::Framebuffer {

void setProvider(Display::FramebufferProvider fbProvider) {
	provider = fbProvider;
}

void drawPixel(uint32_t x, uint32_t y, Display::RGBColor color) {
	provider.drawPixel(x, y, color);
}

void drawRect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, Display::RGBColor color) {
	provider.drawRect(x, y, w, h, color);
}

void copyArea(uint32_t x1, uint32_t y1, uint32_t x2, uint32_t y2, uint32_t w, uint32_t h) {
	provider.copyArea(x1, y1, x2, y2, w, h);
}

uint32_t getWidth() {
	return provider.getWidth();
}

uint32_t getHeight() {
	return provider.getHeight();
}

}	 // namespace zero::Video::Framebuffer