#pragma once

#include <interface/display/framebufferProvider.hpp>

namespace zero::Video::Framebuffer {

void setProvider(Display::FramebufferProvider fbProvider);

/**
 * @brief 画单个像素
 *
 * @param x 像素的x轴位置
 * @param y 像素的y轴位置
 * @param color 像素的颜色
 */
void drawPixel(uint32_t x, uint32_t y, Display::RGBColor color);

/**
 * @brief 画矩形
 *
 * @param x 矩形起始点的x轴位置
 * @param y 矩形起始点的y轴位置
 * @param w 矩形宽度
 * @param h 矩形高度
 * @param color 矩形的颜色
 */
void drawRect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, Display::RGBColor color);

/**
 * @brief 将显存中的某个矩形区域复制到显存的另一区域
 *
 * @param x1 起始点的x轴坐标
 * @param y1 起始点的y轴坐标
 * @param x2 目标点的x轴坐标
 * @param y2 目标点的y轴坐标
 * @param w 矩形宽度
 * @param h 矩形高度
 */
void copyArea(uint32_t x1, uint32_t y1, uint32_t x2, uint32_t y2, uint32_t w, uint32_t h);

uint32_t getWidth();

uint32_t getHeight();

}	 // namespace zero::Video::Framebuffer