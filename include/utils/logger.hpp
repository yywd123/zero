#pragma once

#include <video/asciiRenderer.hpp>
#include <video/framebufferConsole.hpp>

#include <zero/arch/smp.hpp>
#include <zero/arch/asmHelper.hpp>

#include <utils/lock.hpp>

namespace zero::Logger {

extern SpinLock loggerLock;

inline void
print(char c) {
	Video::FbConsole::print(c);
}

inline void
print(const char *s) {
	while(*s != 0) print(*s++);
}

inline void
printInt(int64_t i) {
	if(i < 0) {
		print('-');
		i = -i;
	}
	if(i > 9) {
		printInt(i / 10);
	}
	print('0' + i % 10);
}

inline void
printUInt(uint64_t i, uint8_t n) {	//  统一打印十六进制
	if(i == 0) {
		for(uint8_t j = 0; j < n; ++j) print('0');
		return;
	}
	const char *digits = "0123456789abcdef";
	char buf[17] = {0};
	for(uint8_t j = 16; j != 0; --j) {
		buf[j - 1] = digits[i & 0xf];
		i >>= 4;
	}

	const char *p = &buf[16 - n];

	print(p);
}

inline void
print(int8_t i) {
	printInt(i);
}

inline void
print(uint8_t byte) {
	printUInt(byte, 2);
}

inline void
print(int16_t i) {
	printInt(i);
}

inline void
print(uint16_t i) {
	printUInt(i, 4);
}

inline void
print(int32_t i) {
	printInt(i);
}

inline void
print(uint32_t i) {
	printUInt(i, 8);
}

inline void
print(int64_t i) {
	printInt(i);
}

inline void
print(uint64_t i) {
	printUInt(i, 16);
}

inline void
print(index_t i) {
	print('#');
	printInt(i);
}

inline void
print(bool b) {
	if(b)
		print("true");
	else
		print("false");
}

inline void
print(nullptr_t) {
	print("nullptr");
}

template<typename T>
inline void
print(T *p) {
	print("ptr[0x");
	printUInt((uint64_t)p, 16);
	print(']');
}

template<typename T>
inline void
print(T) {
	print("[unknown type]");
}

inline void
printf(const char *fmt) {
	while(*fmt) {
		if(*fmt == '@' && *(++fmt) != '@') {
			print("???");
		}
		print(*fmt++);
	}
}

/**
 * @bug 有时候我们想要用printf打印只打印一个值 传进来的fmt直接就是"@"
 * 			这样会无法打印
 * 			解决方法:	随便在fmt字符串里面加点什么就正常了 千万不要只有@
 */
template<typename T, typename... Args>
inline void
printf(const char *fmt, const T value, const Args... args) {
	while(*fmt) {
		if(*fmt == '@' && *(++fmt) != '@') {
			print(value);
			printf(fmt, args...);
			return;
		}
		print(*fmt++);
	}
}

typedef enum class LogLevel {
	DEBUG,
	INFO,
	WARN,
	ERROR,
	FATAL
} LogLevel;

template<typename... Args>
inline void
log(LogLevel level, const char *msg, const Args... args) {
#ifdef NDEBUG
	if(level == LogLevel::DEBUG) return;
#endif
	if(level == LogLevel::FATAL) goto noAcquire;

	//	单核情况下 还禁止中断 不返回就等于直接原地挂起了(
	if(loggerLock.locked() && Arch::SMP::activeCores() == 1 && (AsmHelper::rflags() & BIT(9)) == 0)
		return;

	if(!loggerLock.acquire(1, TimeUnit::MILLISECONDS))
		return;

noAcquire:

	print('[');
	switch(level) {
		default:
		case LogLevel::DEBUG:
			Video::FbConsole::setFontColor(0x018070);
			print("DEBUG");
			break;
		case LogLevel::INFO:
			Video::FbConsole::setFontColor(0x2ecc40);
			print("INFO");
			break;
		case LogLevel::WARN:
			Video::FbConsole::setFontColor(0xff851b);
			print("WARN");
			break;
		case LogLevel::ERROR:
			Video::FbConsole::setFontColor(0xff4136);
			print("ERROR");
			break;
		case LogLevel::FATAL:
			Video::FbConsole::setFontColor(0xaa0000);
			print("FATAL");
			break;
	}
	Video::FbConsole::setFontColor(Video::AsciiRenderer::defaultFontColor);
	print("] \t");
	printf(msg, args...);
	print("\r\n");	//	/\r\n用来防止串口终端之类换行不会自动回到行首的问题

	loggerLock.release();
}

}	 // namespace zero::Logger

using Logger::LogLevel;

#ifndef NDEBUG
#define SHOWVAL(val) Logger::log(LogLevel::DEBUG, #val "=@", val)
#else
#define SHOWVAL(val)
#endif
