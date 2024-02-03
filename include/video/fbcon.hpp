#pragma once

#include <zero/display/display.hpp>

namespace zero::Video::FbConsole {

void updateSize();
void setFontColor(Display::RGBColor color);
void setBackgroundColor(Display::RGBColor color);

void print(char c);
void print(const char *str);

uint32_t getMaxColumn();
uint32_t getMaxRow();

}	 // namespace zero::Video::FbConsole