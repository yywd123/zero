#pragma once

#include <stdint.h>
#include <stddef.h>

typedef long long index_t;

#define ___iter(type, var, n) for(type var = 0; var < (type)(n); ++var)
#define __iter(var, n) ___iter(int, var, n)
#define _iter(n) __iter(i, n)
#define loop while(1)

#define BIT(n) (1ull << (n))
#define checkFlag(var, flag) ((var & flag) != 0)

#define ASM __asm__ __volatile__

#define getAddressFromSymbol(out, symbol) ASM("lea " symbol "(%%rip), %0" \
																							: "=r"(out))

#define __divceil(a, b) (((a) + (b)-1) / (b))

#define __attr(x, ...) __attribute__((x, ##__VA_ARGS__))
#define __packed __attr(packed)
#define __aligned(x) __attr(aligned(x))
#define __naked __attr(naked);

#define __UNREACHABLE __builtin_unreachable()

#ifdef NDEBUG
#define __debug if(0)
#else
#define __debug if(1)
#endif

#define sizeof_binary(name) ((size_t)((uint8_t *)&__end_##name - (uint8_t *)&__##name))

#ifdef __cplusplus
#define __extern_binary(type, name) extern "C" type __##name, __end_##name

#include <basedefs.hpp>

#else
#define __extern_binary(type, name) extern "C" type __##name, __end_##name
#endif

#define extern_binary(name) __extern_binary(const char, name)

extern "C" int printf(const char *fmt, ...);