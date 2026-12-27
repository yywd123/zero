#pragma once

#include <stdint.h>

/*
 * x86_64 local PIO family area (area_id 0x80), inside the per-architecture
 * 0x80..0xff band; other architectures use that band independently. 这些操作
 * 语义直接绑定 x86_64 特有机能，不承诺在其他 Zero 架构上存在；其他架构调用
 * 这些编号走 unknown-syscall -> -ENOSYS。
 */
#define ZERO_EXPERIMENTAL_X86_64_SYSCALL_PIO_READ UINT64_C(0x7f008000)
#define ZERO_EXPERIMENTAL_X86_64_SYSCALL_PIO_WRITE UINT64_C(0x7f008001)
