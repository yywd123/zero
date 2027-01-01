#pragma once

#include <stdint.h>

#include <zero/experimental/x86_64.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_x86_64_pio_read(uint64_t grant,
		uint64_t offset, uint32_t width) {
	return zero_syscall6(ZERO_EXPERIMENTAL_X86_64_SYSCALL_PIO_READ,
		grant, offset, width, 0, 0, 0);
}

static inline int64_t zero_experimental_x86_64_pio_write(uint64_t grant,
		uint64_t offset, uint32_t width, uint32_t value) {
	return zero_syscall6(ZERO_EXPERIMENTAL_X86_64_SYSCALL_PIO_WRITE,
		grant, offset, width, value, 0, 0);
}
