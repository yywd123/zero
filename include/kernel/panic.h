#pragma once

#include <kernel/log.h>
#include <stdint.h>
#include <utils/lock.h>
#include <kernel/meta.h>

[[noreturn]] void panic_impl(const char *fmt, ...);

#define panic(msg, ...)                                                        \
	do {                                                                         \
		panic_impl(msg, ##__VA_ARGS__);                                             \
	} while(0)

#define always_assert(expr)                                                    \
	do {                                                                         \
		int __val__ = !(expr);                                                     \
		if(__val__) {                                                              \
			panic("Assertion failed in " __FILE__ ":%d: " #expr "\n",                \
					 __LINE__);                                                       \
		}                                                                          \
	} while(0)

#ifdef DEBUG
#define IS_DEBUG_BUILD (true)
#define assert(expr) always_assert(expr)
#define debug_msg(msg, ...) printk(msg "\n", ##__VA_ARGS__)
#else
#define IS_DEBUG_BUILD (false)
#define assert(expr) ((void)0)
#define debug_msg(msg, ...)
#endif
