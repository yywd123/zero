#pragma once

#include <zero/abi.h>

int64_t zero_syscall6(uint64_t number, uint64_t argument0,
	uint64_t argument1, uint64_t argument2, uint64_t argument3,
	uint64_t argument4, uint64_t argument5);

void *memcpy(void *destination, const void *source, size_t size);
void *memset(void *destination, int value, size_t size);

/*
 * 所有 public syscall wrapper 都以 inline 形式放在各 experimental 头中；
 * 这里在 zero_syscall6 声明之后统一引入需要稳定 runtime 名称的几组。
 * wrapper 头自身也会 include <zero/runtime.h>，pragma once + 声明顺序保证
 * 单独 include 任一 wrapper 头时同样能看到 zero_syscall6。
 */
#include <zero/experimental/capability_syscall.h>
#include <zero/experimental/clock_syscall.h>
#include <zero/experimental/execution_syscall.h>
#include <zero/experimental/memory_object_syscall.h>
