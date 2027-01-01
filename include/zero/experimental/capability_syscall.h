#pragma once

#include <stdint.h>

#include <zero/experimental/capability.h>
#include <zero/runtime.h>

static inline int64_t zero_cap_close(uint64_t handle) {
	return zero_syscall6(SYSCALL_CAP_CLOSE, handle, 0, 0, 0, 0, 0);
}

static inline int64_t zero_cap_duplicate(uint64_t source, uint64_t rights,
		uint32_t flags) {
	return zero_syscall6(SYSCALL_CAP_DUPLICATE, source, rights, flags,
		0, 0, 0);
}

static inline int64_t zero_cap_revoke(uint64_t handle) {
	return zero_syscall6(SYSCALL_CAP_REVOKE, handle, 0, 0, 0, 0, 0);
}

static inline int64_t zero_cap_derive(uint64_t source, uint64_t target_process,
		uint64_t rights, uint32_t flags, uint16_t expected_object_type) {
	return zero_syscall6(SYSCALL_CAP_DERIVE, source, target_process, rights,
		flags, expected_object_type, 0);
}

static inline int64_t zero_cap_move(uint64_t source, uint64_t target_process,
		uint64_t rights, uint32_t flags, uint16_t expected_object_type) {
	return zero_syscall6(SYSCALL_CAP_MOVE, source, target_process, rights,
		flags, expected_object_type, 0);
}
