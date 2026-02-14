#pragma once

#ifndef __ASSEMBLER__
#define BIT(n) (1ull << (n))
#else
#define BIT(n) (1 << (n))
#endif

#ifndef __ASSEMBLER__

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include <errno.h>

#define _KERNEL_VERSION_ID "dev"

#define __packed __attribute__((packed))
#define __maybe_unused __attribute__((__unused__))

#define __unlikely(cond) __builtin_expect(!!(cond), 0)
#define __likely(cond) __builtin_expect(!!(cond), 1)

#define static_assert _Static_assert
#define __early_panic(i, j) __asm__ volatile("movq %0, %%rcx; movq %1, %%rdx; movq $0x0d000721, %%rax;int $1" ::"r"((uint64_t)i), "r"((uint64_t)j) : "memory")

#define incbin_sizeof(name) ((size_t)((uint8_t *)&__end_##name - (uint8_t *)&__##name))
#define incbin_extern(name) extern char __##name, __end_##name

#define container_of(ptr, type, member)                                        \
	({                                                                           \
		const typeof(((type *)0)->member) *__mptr = (ptr);                         \
		(type *)((char *)__mptr - offsetof(type, member));                         \
	})

typedef int64_t status_t;

typedef unsigned short char16_t;
typedef unsigned int char32_t;

#else

#endif /* !__ASSEMBLER__ */