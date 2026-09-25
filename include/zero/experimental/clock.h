#pragma once

#include <stdint.h>

/*
 * 单调时钟读取的系统调用编号。
 *
 * 迁移理由与 `capability.h` 相同。本区域独占 `area_id` 0x0a，编号编码见
 * `doc/roadmap/entry-abi.md`。
 *
 * 该调用不接受参数、不返回句柄，没有 descriptor 也没有版本字段，因此不定义
 * ABI epoch。
 */

#define SYSCALL_CLOCK_MONOTONIC UINT64_C(0x7f000a00)
