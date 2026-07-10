#pragma once

#include <kernel/log.h>
#include <utils/lock.h>
#include <kernel_meta.h>

#define always_assert(expr)                                                    \
	do {                                                                         \
		int __val__ = !(expr);                                                     \
		if(__val__) {                                                              \
			printk("Assertion failed in " __FILE__ ":%d: " #expr "\n",                \
					 __LINE__);                                                       \
			log_flush();                                                             \
			while(1) { asm volatile("hlt"); }                                        \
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

#define panic(msg, ...)                                                        \
	do {                                                                         \
		printk("panic: " msg "\n", ##__VA_ARGS__);                                 \
		log_flush();                                                               \
		asm("int3");                                                               \
		while(1) { asm volatile("hlt"); }                                          \
	} while(0)
