#pragma once

#include <stdint.h>

/*
 * 内核日志写入的系统调用编号。
 *
 * 迁移理由与 `capability.h` 相同。本区域独占 `area_id` 0x0b，编号编码见
 * `doc/roadmap/entry-abi.md`。
 *
 * 该入口是过渡形态：`doc/status/current_todo.md` 登记在 userspace
 * observability service 就位后删除它及全部授权、dispatcher 和 integration
 * 调用方。删除时本区域整体回收，不需要为它保留占位。它没有 descriptor，
 * 不定义 ABI epoch。
 */

#define SYSCALL_DEBUG_WRITE UINT64_C(0x7f000b00)
