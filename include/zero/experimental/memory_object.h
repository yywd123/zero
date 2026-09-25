#pragma once

#include <stdint.h>

/*
 * Memory Object 操作的核心系统调用编号。
 *
 * 迁移理由与 `capability.h` 相同：这批编号原先是 `include/zero/abi.h` 的低端
 * 分配，在无已发布二进制、无持久数据和无第三方消费者的阶段不构成保留位。
 *
 * 本区域独占 `area_id` 0x08，编号编码见 `doc/roadmap/entry-abi.md`。这些操作
 * 只接收 handle、地址和长度，没有 descriptor，因此不定义 ABI epoch。
 */

#define SYSCALL_MEMORY_CREATE UINT64_C(0x7f000800)
#define SYSCALL_MEMORY_MAP UINT64_C(0x7f000801)
#define SYSCALL_MEMORY_UNMAP UINT64_C(0x7f000802)
#define SYSCALL_MEMORY_PROTECT UINT64_C(0x7f000803)
#define SYSCALL_MEMORY_SEAL UINT64_C(0x7f000804)
