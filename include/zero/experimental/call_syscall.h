#pragma once

#include <zero/experimental/call.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_call_submit(uint64_t endpoint,
		const zero_experimental_call_submit_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CALL_SYSCALL_SUBMIT, endpoint,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_call_receive(uint64_t endpoint,
		zero_experimental_call_receive_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CALL_SYSCALL_RECEIVE, endpoint,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_call_reply(uint64_t reply,
		const zero_experimental_call_reply_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CALL_SYSCALL_REPLY, reply,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_call_completion_read(
		uint64_t completion,
		zero_experimental_call_completion_read_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ,
		completion, (uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_call_cancel(uint64_t completion) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CALL_SYSCALL_CANCEL, completion,
		0, 0, 0, 0, 0);
}
