#pragma once

#include <zero/display/display.hpp>

namespace zero::Video::Framebuffer {

typedef struct {
	/**
	 * @brief 画单个像素
	 *
	 * @param x 像素的x轴位置
	 * @param y 像素的y轴位置
	 * @param color 像素的颜色
	 */
	Fn<void, uint32_t, uint32_t, Display::RGBColor> drawPixel;

	/**
	 * @brief 画矩形
	 *
	 * @param x 矩形起始点的x轴位置
	 * @param y 矩形起始点的y轴位置
	 * @param w 矩形宽度
	 * @param h 矩形高度
	 * @param color 矩形的颜色
	 */
	Fn<void, uint32_t, uint32_t, uint32_t, uint32_t, Display::RGBColor> drawRect;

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
	Fn<void, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t> copyArea;

	/**
	 * @brief 获取framebuffer的宽度
	 */
	Fn<uint32_t> getWidth;

	/**
	 * @brief 获取framebuffer的高度
	 */
	Fn<uint32_t> getHeight;

	void *extension;
} Device;

}	 // namespace zero::Video::Framebuffer