#pragma once

#include <zero/display/display.hpp>

namespace zero::Video::AsciiRenderer {

constexpr Display::RGBColor defaultFontColor = 0xaaaaaa;

/**
 * @brief 渲染一个字符
 * @param x 字符的x轴位置
 * @param y 字符的y轴位置
 * @param fontColor 字体颜色
 * @param c 字符
 */
void renderChar(uint32_t x, uint32_t y, Display::RGBColor fontColor, char c);

}	 // namespace zero::Video::AsciiRenderer