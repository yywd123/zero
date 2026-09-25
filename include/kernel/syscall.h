#pragma once

#include <zero/abi.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/construction.h>
#include <zero/experimental/debug.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/memory_object.h>
#include <zero/experimental/call.h>
#include <zero/experimental/endpoint.h>
#include <zero/experimental/memory_slice.h>
#include <zero/experimental/wait.h>
#include <kernel/intr.h>
#include <kernel/kobject.h>

#define SYSCALL_VECTOR INTERRUPT_VECTOR_SYSCALL

/*
 * 错误码不需要在这里做一致性断言：`E*` 只是 <zero/abi.h> 中 `SYSCALL_E*` 的别名，
 * 名字和数值只有一个定义处，集合差异和数值漂移在结构上都不可能出现。
 * 内核返回的负值与 userspace 观察到的 -SYSCALL_E* 是同一组符号。
 */

void syscall_init(void);
