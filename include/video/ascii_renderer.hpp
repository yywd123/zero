#pragma once

#include <zero/display/display.hpp>

namespace zero::Video::AsciiRenderer {

#define ASCII_FONT_DEFAULT_COLOR (0xaaaaaa)

typedef struct {
	const char *name;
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

}	 // namespace zero::Video::AsciiRenderer