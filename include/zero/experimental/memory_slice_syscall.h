#pragma once

#include <zero/experimental/memory_slice.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_memory_slice_create(
		const zero_experimental_memory_slice_create_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE,
		(uintptr_t)descriptor, 0, 0, 0, 0, 0);
}
