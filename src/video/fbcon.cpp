#include <video/fbcon.hpp>
#include <video/framebuffer.hpp>
#include <video/ascii_renderer.hpp>

#include <utils/lock.hpp>
#include <utils/string.hpp>
#include <utils/math_helper.hpp>

static uint32_t column = 0;
static uint32_t row = 0;
static uint32_t cursorX = 0;
static uint32_t cursorY = 0;
static uint32_t _cursorX = 0;
static uint32_t _cursorY = 0;

static Display::RGBColor fontColor = ASCII_FONT_DEFAULT_COLOR;
static Display::RGBColor backgroundColor = 0;

static Display::RGBColor palette[] = {
		0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xc0c0c0,
		0x808080, 0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff, 0x00ffff, 0xffffff,
		0x000000, 0x00005f, 0x000087, 0x0000af, 0x0000d7, 0x0000ff, 0x005f00, 0x005f5f,
		0x005f87, 0x005faf, 0x005fd7, 0x005fff, 0x008700, 0x00875f, 0x008787, 0x0087af,
		0x0087d7, 0x0087ff, 0x00af00, 0x00af5f, 0x00af87, 0x00afaf, 0x00afd7, 0x00afff,
		0x00d700, 0x00d75f, 0x00d787, 0x00d7af, 0x00d7d7, 0x00d7ff, 0x00ff00, 0x00ff5f,
		0x00ff87, 0x00ffaf, 0x00ffd7, 0x00ffff, 0x5f0000, 0x5f005f, 0x5f0087, 0x5f00af,
		0x5f00d7, 0x5f00ff, 0x5f5f00, 0x5f5f5f, 0x5f5f87, 0x5f5faf, 0x5f5fd7, 0x5f5fff,
		0x5f8700, 0x5f875f, 0x5f8787, 0x5f87af, 0x5f87d7, 0x5f87ff, 0x5faf00, 0x5faf5f,
		0x5faf87, 0x5fafaf, 0x5fafd7, 0x5fafff, 0x5fd700, 0x5fd75f, 0x5fd787, 0x5fd7af,
		0x5fd7d7, 0x5fd7ff, 0x5fff00, 0x5fff5f, 0x5fff87, 0x5fffaf, 0x5fffd7, 0x5fffff,
		0x870000, 0x87005f, 0x870087, 0x8700af, 0x8700d7, 0x8700ff, 0x875f00, 0x875f5f,
		0x875f87, 0x875faf, 0x875fd7, 0x875fff, 0x878700, 0x87875f, 0x878787, 0x8787af,
		0x8787d7, 0x8787ff, 0x87af00, 0x87af5f, 0x87af87, 0x87afaf, 0x87afd7, 0x87afff,
		0x87d700, 0x87d75f, 0x87d787, 0x87d7af, 0x87d7d7, 0x87d7ff, 0x87ff00, 0x87ff5f,
		0x87ff87, 0x87ffaf, 0x87ffd7, 0x87ffff, 0xaf0000, 0xaf005f, 0xaf0087, 0xaf00af,
		0xaf00d7, 0xaf00ff, 0xaf5f00, 0xaf5f5f, 0xaf5f87, 0xaf5faf, 0xaf5fd7, 0xaf5fff,
		0xaf8700, 0xaf875f, 0xaf8787, 0xaf87af, 0xaf87d7, 0xaf87ff, 0xafaf00, 0xafaf5f,
		0xafaf87, 0xafafaf, 0xafafd7, 0xafafff, 0xafd700, 0xafd75f, 0xafd787, 0xafd7af,
		0xafd7d7, 0xafd7ff, 0xafff00, 0xafff5f, 0xafff87, 0xafffaf, 0xafffd7, 0xafffff,
		0xd70000, 0xd7005f, 0xd70087, 0xd700af, 0xd700d7, 0xd700ff, 0xd75f00, 0xd75f5f,
		0xd75f87, 0xd75faf, 0xd75fd7, 0xd75fff, 0xd78700, 0xd7875f, 0xd78787, 0xd787af,
		0xd787d7, 0xd787ff, 0xd7af00, 0xd7af5f, 0xd7af87, 0xd7afaf, 0xd7afd7, 0xd7afff,
		0xd7d700, 0xd7d75f, 0xd7d787, 0xd7d7af, 0xd7d7d7, 0xd7d7ff, 0xd7ff00, 0xd7ff5f,
		0xd7ff87, 0xd7ffaf, 0xd7ffd7, 0xd7ffff, 0xff0000, 0xff005f, 0xff0087, 0xff00af,
		0xff00d7, 0xff00ff, 0xff5f00, 0xff5f5f, 0xff5f87, 0xff5faf, 0xff5fd7, 0xff5fff,
		0xff8700, 0xff875f, 0xff8787, 0xff87af, 0xff87d7, 0xff87ff, 0xffaf00, 0xffaf5f,
		0xffaf87, 0xffafaf, 0xffafd7, 0xffafff, 0xffd700, 0xffd75f, 0xffd787, 0xffd7af,
		0xffd7d7, 0xffd7ff, 0xffff00, 0xffff5f, 0xffff87, 0xffffaf, 0xffffd7, 0xffffff,
		0x080808, 0x121212, 0x1c1c1c, 0x262626, 0x303030, 0x3a3a3a, 0x444444, 0x4e4e4e,
		0x585858, 0x626262, 0x6c6c6c, 0x767676, 0x808080, 0x8a8a8a, 0x949494, 0x9e9e9e,
		0xa8a8a8, 0xb2b2b2, 0xbcbcbc, 0xc6c6c6, 0xd0d0d0, 0xdadada, 0xe4e4e4, 0xeeeeee};

static SpinLock lock;

namespace zero::Video::FbConsole {

void updateSize() {
	column = Framebuffer::getWidth() / AsciiRenderer::getFontAlignedWidth();
	row = Framebuffer::getHeight() / AsciiRenderer::getFontAlignedHeight();
}

void setFontColor(Display::RGBColor color) {
	fontColor = color;
}

void setBackgroundColor(Display::RGBColor color) {
	backgroundColor = color;
}

void parseAnsi(const char *&str) {
	if(*str == 'c') {
		cursorX = 0;
		cursorY = 0;
	clear:
		Framebuffer::drawRect(0, 0, Framebuffer::getWidth(), Framebuffer::getHeight(), backgroundColor);

		++str;
		return;
	}

	if(*str != '[') return;

	uint16_t paramStack[255] = {0};
	uint16_t paramCount = 0;

	++str;

	while(*str) {
		if(unlikely(String::isAlpha(*str))) {
			uint32_t fw = AsciiRenderer::getFontAlignedWidth();
			uint32_t fh = AsciiRenderer::getFontAlignedHeight();
			// klogi("ansi: %u params detected, using method '%c'\n", paramCount, *str);
			switch(*str) {
				case 'A': {
					if(!paramStack[0]) ++paramStack[0];
					uint32_t offset = MathHelper::min<uint32_t>(cursorY, paramStack[0]);
					cursorY -= offset;
				} break;
				case 'B': {
					if(!paramStack[0]) ++paramStack[0];
					uint32_t offset = MathHelper::min<uint32_t>(row - cursorY, paramStack[0]);
					cursorY += offset;
				} break;
				case 'C': {
					if(!paramStack[0]) ++paramStack[0];
					uint32_t offset = MathHelper::min<uint32_t>(column - cursorX, paramStack[0]);
					cursorX += offset;
				} break;
				case 'D': {
					if(!paramStack[0]) ++paramStack[0];
					uint32_t offset = MathHelper::min<uint32_t>(cursorX, paramStack[0]);
					cursorX -= offset;
				} break;
				case 'E': {
					if(!paramStack[0]) ++paramStack[0];
					uint32_t offset = MathHelper::min<uint32_t>(cursorY, paramStack[0]);
					cursorY += offset;
					cursorX = 0;
				} break;
				case 'F': {
					if(!paramStack[0]) ++paramStack[0];
					uint32_t offset = MathHelper::min<uint32_t>(row - cursorY, paramStack[0]);
					cursorY -= offset;
					cursorX = 0;
				} break;
				case 'G': {
					if(paramStack[0]) --paramStack[0];
					cursorX = MathHelper::min<uint32_t>(column, paramStack[0]);
				} break;
				case 'f':
				case 'H': {
					if(paramStack[0]) --paramStack[0];
					if(paramStack[1]) --paramStack[1];
					cursorX = MathHelper::min<uint32_t>(column, paramStack[0]);
					cursorY = MathHelper::min<uint32_t>(row, paramStack[1]);
				} break;
				case 'J': {
					if(paramStack[0] > 1) goto clear;

					if(paramStack[0] == 0) {
						Framebuffer::drawRect(0, (cursorY + 1) * fh, Framebuffer::getWidth(), (row - cursorY) * fh, backgroundColor);
					} else {
						Framebuffer::drawRect(0, 0, Framebuffer::getWidth(), cursorY * fh - 1, backgroundColor);
					}
					goto eraseLine;
				} break;
				case 'K': {
				eraseLine:
					if(paramStack[0] == 0) {
						Framebuffer::drawRect((cursorX + 1) * fw, cursorY * fh, (column - cursorX - 1) * fw, fh, backgroundColor);
					} else if(paramStack[0] == 1) {
						Framebuffer::drawRect(0, cursorY * fh, cursorX * fw - 1, fh, backgroundColor);
					} else {
						Framebuffer::drawRect(0, cursorY * fh, Framebuffer::getWidth(), fh, backgroundColor);
					}
				} break;
				case 'S': {
					if(!paramStack[0]) ++paramStack[0];

					uint32_t offset = MathHelper::min<uint32_t>(row, paramStack[0]);
					Framebuffer::copyArea(0, fh * offset, 0, 0, Framebuffer::getWidth(), fh * (row - offset));
					Framebuffer::drawRect(0, fh * (row - offset), Framebuffer::getWidth(), fh * offset, backgroundColor);
				} break;
				case 'T': {
					if(!paramStack[0]) ++paramStack[0];

					uint32_t offset = MathHelper::min<uint32_t>(row, paramStack[0]);
					Framebuffer::copyArea(0, 0, 0, fh * offset, Framebuffer::getWidth(), fh * (row - offset));
					Framebuffer::drawRect(0, 0, Framebuffer::getWidth(), fh * offset, backgroundColor);
				} break;
				case 's': {
					_cursorX = cursorX;
					_cursorY = cursorY;
				} break;
				case 'u': {
					cursorX = _cursorX;
					cursorY = _cursorY;
				} break;
				case 'm': {
					uint16_t paramIndex = 0;
					if(!paramCount) {
					resetAttr:
						setFontColor(ASCII_FONT_DEFAULT_COLOR);
						setBackgroundColor(0);
						AsciiRenderer::setFontStyle(AsciiRenderer::FontStyle::Normal);
					}
					while(paramIndex < paramCount) {
						switch(paramStack[paramIndex++]) {
							case 0:
								goto resetAttr;
							case 1:
								AsciiRenderer::setFontStyle(AsciiRenderer::FontStyle::Bold);
								break;
							case 3:
								AsciiRenderer::setFontStyle(AsciiRenderer::FontStyle::Italic);
								break;
							case 7: {
								Display::RGBColor tmp = backgroundColor;
								backgroundColor = fontColor;
								fontColor = tmp;
							} break;
							case 30 ... 37:
								setFontColor(palette[paramIndex - 1]);
								break;
							case 38:
								if(paramStack[paramIndex] == 5) {
									setFontColor(palette[paramStack[++paramIndex]]);
									++paramIndex;
								} else if(paramStack[paramIndex] == 2) {
									Display::RGBColor color = 0;
									++paramIndex;
									color = paramStack[paramIndex++] & 0xff;
									color <<= fw;
									color |= paramStack[paramIndex++] & 0xff;
									color <<= fw;
									color |= paramStack[paramIndex++] & 0xff;
									setFontColor(color);
								}
								break;
							case 39:
								setFontColor(ASCII_FONT_DEFAULT_COLOR);
								break;
							case 40 ... 47:
								setBackgroundColor(palette[paramIndex - 1]);
								break;
							case 48:
								if(paramStack[paramIndex] == 5) {
									setBackgroundColor(palette[paramStack[++paramIndex]]);
									++paramIndex;
								} else if(paramStack[paramIndex] == 2) {
									Display::RGBColor color = 0;
									++paramIndex;
									color = paramStack[paramIndex++] & 0xff;
									color <<= fw;
									color |= paramStack[paramIndex++] & 0xff;
									color <<= fw;
									color |= paramStack[paramIndex++] & 0xff;
									setBackgroundColor(color);
								}
								break;
							case 49:
								setBackgroundColor(0);
								break;
							default:;
						}
					}
				} break;
				default:;
			}
			++str;
			return;
		} else {
			if(String::isDigit(*str)) {
				uint16_t param = (uint16_t)MathHelper::max<int64_t>(0, String::parseInt(str));
				paramStack[paramCount++] = param;
				++str;
				param /= 10;
				while(param) {
					param /= 10;
					++str;
				}
			} else {
				++str;
			}
		}
	}
}

void print(char c) {
	uint32_t fw = AsciiRenderer::getFontAlignedWidth();
	uint32_t fh = AsciiRenderer::getFontAlignedHeight();

	switch(c) {
		case '\n': {
			if(cursorY < row - 1) {
				++cursorY;
			} else {
				Framebuffer::copyArea(0, fh, 0, 0, column * fw, (row - 1) * fh);
				Framebuffer::drawRect(0, (row - 1) * fh, column * fw, fh, backgroundColor);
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
		case 0:
		case '\e':
		case '\a':
			return;
		default: {
			if(cursorX >= column) print('\n');

			AsciiRenderer::renderChar(cursorX * fw, cursorY * fh, fontColor, backgroundColor, c);
			++cursorX;
		}
	}
}

void print(const char *str) {
	// lock.acquire();
	while(likely(*str != 0)) {
		if(unlikely(*str == '\e')) {
			parseAnsi(++str);
		} else {
			print(*str++);
		}
	}
	lock.release();
}

uint32_t getMaxColumn() {
	return column;
}

uint32_t getMaxRow() {
	return row;
}

}	 // namespace zero::Video::FbConsole
