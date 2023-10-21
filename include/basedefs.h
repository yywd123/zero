#pragma once

#include <stdint.h>
#include <stddef.h>

typedef long long index_t;

#define ___iter(type, val, n) for(type val = 0; val < (type)(n); ++val)
#define __iter(val, n) ___iter(index_t, val, n)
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

#ifdef __cplusplus
#include <basedefs.hpp>
#endif