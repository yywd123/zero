#pragma once

#include <drv/serial.h>

#define always_assert(expr)                                                    \
	do {                                                                         \
		int __val__ = !(expr);                                                     \
		if(__val__) {                                                              \
			serial_printf("Assertion failed in " __FILE__ ":%d: " #expr "\n",        \
										__LINE__);                                                 \
			while(1) { asm volatile("hlt"); }                                        \
		}                                                                          \
	} while(0)

#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#define assert(expr) always_assert(expr)
#endif

#define panic(msg, ...)                                                        \
	do {                                                                         \
		serial_printf("panic: " msg "\n", ##__VA_ARGS__);                          \
		while(1) { asm volatile("hlt"); }                                          \
	} while(0)
