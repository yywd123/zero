#pragma once

#include <stdint.h>

#include <zero/experimental/execution.h>
#include <zero/runtime.h>

static inline int64_t zero_thread_yield(void) {
	return zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
}

static inline __attribute__((noreturn)) void zero_thread_exit(void) {
	(void)zero_syscall6(SYSCALL_THREAD_EXIT, 0, 0, 0, 0, 0, 0);
	__builtin_trap();
}

static inline __attribute__((noreturn)) void process_exit(uint64_t status) {
	(void)zero_syscall6(SYSCALL_PROCESS_EXIT, status, 0, 0, 0, 0, 0);
	__builtin_trap();
}
