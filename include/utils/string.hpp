#pragma once

namespace zero::String {

const char *toLowerCase(const char *str);

index_t indexOf(const char *str, char c);

uint64_t parseHex(const char *str, size_t len);

inline uint8_t parseHexByte(const char *str) {
	return parseHex(str, 2);
}

inline uint16_t parseHexShort(const char *str) {
	return parseHex(str, 4);
}

inline uint32_t parseHexInt(const char *str) {
	return parseHex(str, 8);
}

inline uint64_t parseHexLong(const char *str) {
	return parseHex(str, 16);
}

int64_t parseInt(const char *str);

inline bool isAlpha(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

inline bool isDigit(char c) {
	return (c >= '0' && c <= '9');
}

}	 // namespace zero::String