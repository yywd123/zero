#pragma once

#include <stdint.h>

/*
 * 执行体状态转换的系统调用编号：线程让出与线程/进程终止。
 *
 * 迁移理由与 `capability.h` 相同。本区域独占 `area_id` 0x09，编号编码见
 * `doc/roadmap/entry-abi.md`。
 *
 * 进程与线程的"构造"（create/start/suspend/resume/terminate）属于
 * `construction.h` 的 construction 区域，携带 descriptor 并定义 ABI epoch；
 * 这里只是运行中的状态转换，没有 descriptor，不定义 epoch。
 */

#define SYSCALL_THREAD_YIELD UINT64_C(0x7f000900)
#define SYSCALL_THREAD_EXIT UINT64_C(0x7f000901)
#define SYSCALL_PROCESS_EXIT UINT64_C(0x7f000902)
