#pragma once

#include <zero/experimental/endpoint.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_endpoint_create(
		const zero_experimental_endpoint_create_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE,
		(uintptr_t)descriptor, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_endpoint_send(uint64_t endpoint,
		const zero_experimental_endpoint_send_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND, endpoint,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_endpoint_receive(uint64_t endpoint,
		zero_experimental_endpoint_receive_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE, endpoint,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_endpoint_shutdown(uint64_t endpoint,
		uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN, endpoint,
		flags, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_endpoint_inspect(uint64_t endpoint,
		zero_experimental_endpoint_inspect_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT, endpoint,
		(uintptr_t)descriptor, 0, 0, 0, 0);
}
