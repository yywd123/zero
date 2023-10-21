#include <video/framebufferConsole.hpp>
#include <video/framebuffer.hpp>
#include <video/asciiRenderer.hpp>

static uint32_t column = 0;
static uint32_t row = 0;
static uint32_t cursorX = 0;
static uint32_t cursorY = 0;

static Display::RGBColor fontColor = Video::AsciiRenderer::defaultFontColor;

namespace zero::Video::FbConsole {

void updateSize() {
	column = Framebuffer::getWidth() / 8;
	row = Framebuffer::getHeight() / 14;
}

void setFontColor(Display::RGBColor color) {
	fontColor = color;
}

void print(char c) {
	switch(c) {
		case '\n': {
			if(cursorY < row - 1) {
				++cursorY;
			} else {
				Framebuffer::copyArea(0, 14, 0, 0, column * 8, (row - 1) * 14);
				Framebuffer::drawRect(0, (row - 1) * 14, column * 8, 14, 0);
			}

			goto cr;
		} break;
		case '\b': {
			if(cursorX != 0) --cursorX;
		} break;
		case '\r': {
		cr:
			cursorX = 0;
		} break;
		case '\t': {
			cursorX = (cursorX + 2) & ~0b1;
			if(cursorX >= column) print('\n');
		} break;
		default: {
			if(cursorX >= column) print('\n');

			AsciiRenderer::renderChar(cursorX * 8, cursorY * 14, fontColor, c);
			++cursorX;
		}
	}
}

void print(const char *str) {
	while(*str != 0) print(*str++);
}

}	 // namespace zero::Video::FbConsole
