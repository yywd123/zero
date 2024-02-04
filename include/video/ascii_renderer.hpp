#pragma once

#include <zero/display/display.hpp>

namespace zero::Video::AsciiRenderer {

#define ASCII_FONT_DEFAULT_COLOR (0xaaaaaa)

typedef struct {
	const char *name;
	uint32_t width;
	uint32_t height;
	uint32_t alignedWidth;
	uint32_t alignedHeight;
	void *normal;
	void *bold;
	void *italic;
} FontDescriptor;

enum class FontStyle {
	Normal,
	Bold,
	Italic
};

void initialize();

/**
 * @brief 渲染一个字符
 * @param x 字符的x轴位置
 * @param y 字符的y轴位置
 * @param fontColor 字体颜色
 * @param c 字符
 */
void renderChar(uint32_t x, uint32_t y, Display::RGBColor fontColor, Display::RGBColor backgroundColor, char c);

void setFont(FontDescriptor *font);
void setFontStyle(FontStyle style);

const char *getFontName();
uint32_t getFontWidth();
uint32_t getFontHeight();
uint32_t getFontAlignedWidth();
uint32_t getFontAlignedHeight();

}	 // namespace zero::Video::AsciiRenderer