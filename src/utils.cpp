#include <utils/string.hpp>
#include <utils/timeunit.hpp>

#include <video/fbcon.hpp>
#include <video/ascii_renderer.hpp>

extern "C" int *__errno_location() {
  return nullptr;
}

extern "C" void *memmove(void *dest, const void *src, size_t n) {
	uint8_t *tmp = (uint8_t *)dest;
	const uint8_t *s = (uint8_t *)src;

	if(dest <= src) {
		while(n--)
			*tmp++ = *s++;
	} else {
		tmp += n;
		s += n;
		while(n--)
			*--tmp = *--s;
	}
	return dest;
}

extern "C" int memcmp(const void *buf1, const void *buf2, size_t size) {
	uint8_t *p1 = (uint8_t *)buf1;
	uint8_t *p2 = (uint8_t *)buf2;
	_iter(size) {
		if(p1[i] != p2[i]) return 1;
	}

	return 0;
}

extern "C" void *memset(void *p, int data, size_t size) {
	uint8_t *p1 = (uint8_t *)p;
	_iter(size) {
		p1[i] = (uint8_t)data;
	}

	return p;
}

namespace zero {
namespace String {
const char *toLowerCase(const char *str) {
	char *s = (char *)str;
	_iter(__length(str)) {
		if(str[i] >= 'A' && str[i] <= 'Z') s[i] += 32;
	}

	return str;
}

index_t indexOf(const char *str, char c) {
	_iter(__length(str)) {
		if(str[i] == c) return i;
	}

	return -1;
}

uint64_t parseHex(const char *str, size_t len) {
	uint64_t result = 0;
	const char *hexDigits = "0123456789abcdef";

	_iter(len) {
		index_t j = 0;
		if(str[i] == 0 || (j = indexOf(hexDigits, str[i])) == -1) break;
		result *= 16;
		result += j;
	}

	return result;
}

int64_t parseInt(const char *str) {
	int64_t result = 0;
	size_t len = __length(str);
	bool isNegative = false;

	if(str[0] == '-') {
		isNegative = true;
		str++;
		len--;
	}

	for(size_t i = 0; i < len; i++) {
		if(!String::isDigit(str[i])) break;
		result *= 10;
		result += str[i] - '0';
	}

	return isNegative ? (-result) : result;
}
}	 // namespace String

namespace TimeUnit {

inline uint64_t
x(uint64_t a, uint64_t b, uint64_t over) {
	if(a > over) return ~0ull;
	return a * b;
}

uint64_t
convert(Unit inputUnit, uint64_t time, Unit outputUnit) {
	switch(inputUnit) {
		case DAYS: {
			switch(outputUnit) {
				case DAYS: return time;
				case HOURS: return x(time, 24, 384307168202282325);
				case MINUTE: return x(time, 1440, 6405119470038038);
				case SECONDS: return x(time, 86400, 106751991167300);
				case MILLISECONDS: return x(time, 86400000, 106751991167);
				case MICROSECONDS: return x(time, 86400000000, 106751991);
				case NANOSECONDS: return x(time, 86400000000000, 106751);
			}
		} break;
		case HOURS: {
			switch(outputUnit) {
				case DAYS: return time / 24;
				case HOURS: return time;
				case MINUTE: return x(time, 60, 153722867280912930);
				case SECONDS: return x(time, 3600, 2562047788015215);
				case MILLISECONDS: return x(time, 3600000, 2562047788015);
				case MICROSECONDS: return x(time, 3600000000, 2562047788);
				case NANOSECONDS: return x(time, 3600000000000, 2562047);
			}
		} break;
		case MINUTE: {
			switch(outputUnit) {
				case DAYS: return time / 1440;
				case HOURS: return time / 60;
				case MINUTE: return time;
				case SECONDS: return x(time, 60, 153722867280912930);
				case MILLISECONDS: return x(time, 60000, 153722867280912);
				case MICROSECONDS: return x(time, 60000000, 153722867280);
				case NANOSECONDS: return x(time, 60000000000, 153722867);
			}
		} break;
		case SECONDS: {
			switch(outputUnit) {
				case DAYS: return time / 86400;
				case HOURS: return time / 3600;
				case MINUTE: return time / 60;
				case SECONDS: return time;
				case MILLISECONDS: return x(time, 1000, 9223372036854775);
				case MICROSECONDS: return x(time, 1000000, 9223372036854);
				case NANOSECONDS: return x(time, 1000000000, 9223372036);
			}
		} break;
		case MILLISECONDS: {
			switch(outputUnit) {
				case DAYS: return time / 86400000;
				case HOURS: return time / 3600000;
				case MINUTE: return time / 60000;
				case SECONDS: return time / 1000;
				case MILLISECONDS: return time;
				case MICROSECONDS: return x(time, 1000, 9223372036854775);
				case NANOSECONDS: return x(time, 1000000, 9223372036854);
			}
		} break;
		case MICROSECONDS: {
			switch(outputUnit) {
				case DAYS: return time / 86400000000;
				case HOURS: return time / 3600000000;
				case MINUTE: return time / 60000000;
				case SECONDS: return time / 1000000;
				case MILLISECONDS: return time / 1000;
				case MICROSECONDS: return time;
				case NANOSECONDS: return x(time, 1000, 9223372036854775);
			}
		} break;
		case NANOSECONDS: {
			switch(outputUnit) {
				case DAYS: return time / 86400000000000;
				case HOURS: return time / 3600000000000;
				case MINUTE: return time / 60000000000;
				case SECONDS: return time / 1000000000;
				case MILLISECONDS: return time / 1000000;
				case MICROSECONDS: return time / 1000;
				case NANOSECONDS: return time;
			}
		}
	}

	return 0;
}

}	 // namespace TimeUnit
}	 // namespace zero

#include <nanoprintf/nanoprintf.h>

#define PRINTBUF_SZ 0x200

extern "C" int __printf(const char *fmt, va_list ap) {
	char printBuf[PRINTBUF_SZ] = {0};
	int i = npf_vsnprintf(printBuf, PRINTBUF_SZ, fmt, ap);
	Video::FbConsole::print((const char *)printBuf);
	return i;
}

extern "C" int printf(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	int i = __printf(fmt, ap);
	va_end(ap);
	return i;
}

extern "C" void klog(LogLevel level, const char *fmt, ...) {
	Video::FbConsole::setFontColor(ASCII_FONT_DEFAULT_COLOR);
	Video::FbConsole::print('[');
	switch(level) {
		default:
		case LogLevel::__DEBUG__:
			Video::FbConsole::setFontColor(0x018070);
			Video::FbConsole::print("DEBUG");
			break;
		case LogLevel::__INFO__:
			Video::FbConsole::setFontColor(0x2ecc40);
			Video::FbConsole::print("INFO");
			break;
		case LogLevel::__WARN__:
			Video::FbConsole::setFontColor(0xff851b);
			Video::FbConsole::print("WARN");
			break;
		case LogLevel::__ERROR__:
			Video::FbConsole::setFontColor(0xff4136);
			Video::FbConsole::print("ERROR");
			break;
		case LogLevel::__FATAL__:
			Video::FbConsole::setFontColor(0xaa0000);
			Video::FbConsole::print("FATAL");
			break;
	}

	Video::FbConsole::setFontColor(ASCII_FONT_DEFAULT_COLOR);
	Video::FbConsole::print("] ");

	va_list ap;
	va_start(ap, fmt);
	__printf(fmt, ap);
	va_end(ap);
	Video::FbConsole::print('\n');
}
