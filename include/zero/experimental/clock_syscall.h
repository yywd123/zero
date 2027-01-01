#pragma once

#include <stdint.h>

#include <zero/experimental/clock.h>
#include <zero/runtime.h>

static inline int64_t zero_clock_monotonic(void) {
	return zero_syscall6(SYSCALL_CLOCK_MONOTONIC, 0, 0, 0, 0, 0, 0);
}
