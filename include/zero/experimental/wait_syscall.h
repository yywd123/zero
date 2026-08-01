#pragma once

#include <zero/experimental/wait.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_wait_token_create(
		const zero_experimental_wait_token_create_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE,
		(uintptr_t)descriptor, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_wait_cancel(uint64_t wait_token) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL, wait_token,
		0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_wait_futex_wait(uint32_t *address,
		uint32_t expected, uint64_t flags, uint64_t deadline_ns,
		uint64_t wait_token) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT,
		(uintptr_t)address, expected, flags, deadline_ns, wait_token, 0);
}

static inline int64_t zero_experimental_wait_futex_wake(uint32_t *address,
		uint64_t maximum_count, uint64_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE,
		(uintptr_t)address, maximum_count, flags, 0, 0, 0);
}

static inline int64_t zero_experimental_wait_process_wait(uint64_t process,
		zero_experimental_wait_process_wait_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT, process,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_wait_waitset_create(
		const zero_experimental_wait_waitset_create_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_CREATE,
		(uintptr_t)descriptor, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_wait_waitset_add(uint64_t waitset,
		const zero_experimental_wait_waitset_add_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_ADD, waitset,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_wait_waitset_delete(uint64_t waitset,
		uint64_t registration_id) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_DELETE, waitset,
		registration_id, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_wait_waitset_wait(uint64_t waitset,
		zero_experimental_wait_waitset_wait_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_WAIT, waitset,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}
