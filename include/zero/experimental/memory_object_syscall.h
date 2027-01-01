#pragma once

#include <stdint.h>

#include <zero/experimental/memory_object.h>
#include <zero/runtime.h>

static inline int64_t zero_memory_create(uint64_t size, uint64_t rights,
		uint64_t flags) {
	return zero_syscall6(SYSCALL_MEMORY_CREATE, size, rights, flags,
		0, 0, 0);
}

static inline int64_t zero_memory_map(uint64_t memory, uintptr_t address,
		uint64_t protections) {
	return zero_syscall6(SYSCALL_MEMORY_MAP, memory, address, protections,
		0, 0, 0);
}

static inline int64_t zero_memory_unmap(uint64_t memory) {
	return zero_syscall6(SYSCALL_MEMORY_UNMAP, memory, 0, 0, 0, 0, 0);
}

static inline int64_t zero_memory_protect(uint64_t memory,
		uint64_t protections) {
	return zero_syscall6(SYSCALL_MEMORY_PROTECT, memory, protections,
		0, 0, 0, 0);
}

static inline int64_t zero_memory_seal(uint64_t memory, uint64_t offset,
		uint64_t size, uint64_t seals) {
	return zero_syscall6(SYSCALL_MEMORY_SEAL, memory, offset, size, seals,
		0, 0);
}
