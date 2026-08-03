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
#include <zero/errno.h>

#define _KERNEL_VERSION_ID "dev"

#define asm __asm__

#define __packed __attribute__((packed))
#define __maybe_unused __attribute__((__unused__))

#define __unlikely(cond) __builtin_expect(!!(cond), 0)
#define __likely(cond) __builtin_expect(!!(cond), 1)

#define MEM_1K (1024ull)
#define MEM_1M (MEM_1K * MEM_1K)

#define MEM_4K (0x1000ull)
#define MEM_4KSHIFT (12)
#define MEM_4KMASK (MEM_4K - 1)

#define MEM_2M (0x200000ull)
#define MEM_2MSHIFT (21)
#define MEM_2MMASK (MEM_2M - 1)

#define MEM_1G (0x40000000ull)
#define MEM_1GSHIFT (30)
#define MEM_1GMASK (MEM_1G - 1)

#define BAD_ADDR (0xdeadbeefdeadbeef)

#define TIME_1US (1000ull)
#define TIME_1MS (1000 * TIME_1US)
#define TIME_1S  (1000 * TIME_1MS)

#define static_assert _Static_assert
#define __early_panic(i, j) __asm__ volatile("movq %0, %%rcx; movq %1, %%rdx; movq $0x0d000721, %%rax;int $1" ::"r"((uint64_t)i), "r"((uint64_t)j) : "memory")

#define incbin_sizeof(name) ((size_t)((uint8_t *)&__end_##name - (uint8_t *)&__##name))
#define incbin_extern(name) \
	extern char __##name __attribute__((visibility("hidden"))), \
		__end_##name __attribute__((visibility("hidden")))

#define container_of(ptr, type, member)                                        \
	({                                                                           \
		const typeof(((type *)0)->member) *__mptr = (ptr);                         \
		(type *)((char *)__mptr - offsetof(type, member));                         \
	})

typedef unsigned short char16_t;
typedef unsigned int char32_t;

#define USING(ref, alias) typeof(ref) alias = ref

#else

#endif /* !__ASSEMBLER__ */
