#pragma once

#include <video/framebuffer.hpp>

namespace zero::Display::Utils {

typedef struct {
	uint16_t magic;
	uint32_t fileSize;
	uint32_t reserved0;	 //  = 0
	uint32_t dataOffset;

	uint32_t headerSize;	//  = 40
	uint32_t frameWidth;
	uint32_t frameHeight;
	uint16_t reserved1;
	uint16_t bitsPerPixel;
	uint32_t compressionMode;
	uint32_t imageSize;
	uint32_t horizontalResolution;
	uint32_t verticalResolution;
	uint32_t usedColorCount;
	uint32_t importantColorCount;

	void display(uint32_t x, uint32_t y, bool zeroTransparent = false) {
		if(this->magic != 0x4d42) {
			klogw("Bitmap[@%016x]: invaild magic number", this);
			return;
		}

		if(this->bitsPerPixel != 24) {
			klogw("Bitmap[@%016x]: unsupport format[bitsPerPixel=%d]", this, this->bitsPerPixel);
			return;
		}

		if(this->compressionMode != 0) {
			klogw("Bitmap[@%016x]: unsupport format[compressionMode=%d]", this, this->compressionMode);
			return;
		}

		uint8_t *data = (uint8_t *)this + this->dataOffset;
		uint32_t bytesPerLine = __div_roundup(this->frameWidth * this->bitsPerPixel / 8, 4) * 4;

		__iter(i, this->frameHeight) {
			__iter(j, this->frameWidth) {
				uint32_t offset = i * bytesPerLine + j * 3;
				uint8_t b = data[offset + 0];
				uint8_t g = data[offset + 1];
				uint8_t r = data[offset + 2];
				uint32_t color = (r << 16) | (g << 8) | b;

				if(zeroTransparent && color == 0) continue;
				Video::Framebuffer::drawPixel(x + j, y + this->frameHeight - 1 - i, color);
			}
		}
	}

} __packed Bitmap;

}	 // namespace zero::Display::Utils