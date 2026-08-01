#pragma once

#include <zero/experimental/construction.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_construction_process_create(
		const zero_experimental_construction_process_create_descriptor_t
			*descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE,
		(uintptr_t)descriptor, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_process_terminate(
		uint64_t process, int64_t status) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE,
		process, (uint64_t)status, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_process_inspect(
		uint64_t process,
		zero_experimental_construction_process_inspect_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT,
		process, (uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_thread_create(
		const zero_experimental_construction_thread_create_request_t *request) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE,
		(uintptr_t)request, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_thread_start(
		uint64_t thread) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START,
		thread, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_thread_suspend(
		uint64_t thread) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND,
		thread, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_thread_resume(
		uint64_t thread, uint64_t suspend_token) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME,
		thread, suspend_token, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_thread_terminate(
		uint64_t thread) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE,
		thread, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_thread_inspect(
		uint64_t thread) {
	return zero_syscall6(ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT,
		thread, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_resource_domain_create(
		const zero_experimental_construction_resource_domain_create_descriptor_t
			*descriptor) {
	return zero_syscall6(
		ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_RESOURCE_DOMAIN_CREATE,
		(uintptr_t)descriptor, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_construction_memory_map_into_process(
		uint64_t memory, uint64_t process, uintptr_t address,
		uint64_t protections) {
	return zero_syscall6(
		ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS,
		memory, process, address, protections, 0, 0);
}
