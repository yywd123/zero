#pragma once

#include <stdint.h>
#include <stddef.h>
#include <errno.h>

typedef long long index_t;

#define KERNEL_VERSION "dev"

#define ___iter(type, var, n) for(type var = 0; var < (type)(n); ++var)
#define __iter(var, n) ___iter(uint64_t, var, n)
#define _iter(n) __iter(i, n)
#define loop while(1)

#define BIT(n) (1ull << (n))
#define checkFlag(val, flag) ((val & flag) != 0)
#define addFlag(flag, exp) ((exp) ? (flag) : 0)

#define ASM __asm__ __volatile__
#define getAddressFromSymbol(out, symbol) ASM("lea " symbol "(%%rip), %0" \
																							: "=r"(out))

#define __div_roundup(a, b) (((a) + (b)-1) / (b))

#define __attr(x, ...) __attribute__((x, ##__VA_ARGS__))
#define __packed __attr(packed)
#define __aligned(x) __attr(aligned(x))
#define __naked __attr(naked);

#define __UNREACHABLE __builtin_unreachable()
#define __RET_IP (__builtin_return_address(0))

#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

#ifdef NDEBUG
#define __debug__ if(0)
#else
#define __debug__ if(1)
#endif

#define sizeof_binary(name) ((size_t)((uint8_t *)&__end_##name - (uint8_t *)&__##name))

typedef enum {
	__DEBUG__,
	__INFO__,
	__WARN__,
	__ERROR__,
	__FATAL__
} LogLevel;

#ifdef __cplusplus
#define __extern_binary(type, name) extern "C" type __##name, __end_##name

extern "C" int printf(const char *fmt, ...);
extern "C" void klog(LogLevel level, const char *fmt, ...);

#include <basedefs.hpp>

#else
#define __extern_binary(type, name) extern type __##name, __end_##name

int printf(const char *fmt, ...);
void klog(LogLevel level, const char *fmt, ...);
#endif

#define extern_binary(name) __extern_binary(const char, name)

#define klogd(fmt, ...) __debug__ klog(__DEBUG__, fmt, ##__VA_ARGS__)
#define klogi(fmt, ...) klog(__INFO__, fmt, ##__VA_ARGS__)
#define klogw(fmt, ...) klog(__WARN__, fmt, ##__VA_ARGS__)
#define kloge(fmt, ...) klog(__ERROR__, fmt, ##__VA_ARGS__)
#define klogf(fmt, ...) klog(__FATAL__, fmt, ##__VA_ARGS__)
#define mdebug(fmt, ...) klogd(MODULE_LOGPREFIX fmt, ##__VA_ARGS__)