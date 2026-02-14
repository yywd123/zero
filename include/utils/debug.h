#pragma once

#include <drv/serial.h>
#include <utils/stack_frame.h>
#include <kernel_meta.h>

__always_inline static inline void debug_stacktrace(uint32_t initial_level) {
	uintptr_t base = kmeta_get_image_base();
	uintptr_t end = kmeta_get_image_end();
	uintptr_t caller = 0;
	uint32_t level = initial_level;

	serial_printf("dumping stack trace(most recent call last):\n");
	while((caller = stack_frame_return_address(level))) {
		if(caller < base || caller > end) break;
		serial_printf("\t0x%lx\n", caller - base);

		if(level - initial_level > 13) break;
		++level;
	}

	serial_printf("end dumping\n");
}

#define always_assert(expr)                                                    \
	do {                                                                         \
		int __val__ = !(expr);                                                     \
		if(__val__) {                                                              \
			serial_printf("Assertion failed in " __FILE__ ":%d: " #expr "\n",        \
										__LINE__);                                                 \
			while(1) { asm volatile("hlt"); }                                        \
		}                                                                          \
	} while(0)

#ifdef DEBUG
#define IS_DEBUG_BUILD (true)
#define assert(expr) always_assert(expr)
#define debug_msg(msg, ...) serial_printf(msg "\n", ##__VA_ARGS__)
#else
#define IS_DEBUG_BUILD (false)
#define assert(expr) ((void)0)
#define debug_msg(msg, ...)
#endif

#define panic(msg, ...)                                                        \
	do {                                                                         \
		serial_printf("panic: " msg "\n", ##__VA_ARGS__);                          \
		debug_stacktrace(1);                                                       \
		while(1) { asm volatile("hlt"); }                                          \
	} while(0)
