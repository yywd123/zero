#pragma once

#include <stdint.h>

#include <zero/experimental/resource_grant.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_resource_grant_describe(uint64_t grant,
		zero_experimental_resource_grant_description_t *description) {
	return zero_syscall6(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_DESCRIBE,
		grant, (uintptr_t)description, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_resource_grant_create(uint64_t space,
		const zero_experimental_resource_grant_create_request_t *request) {
	return zero_syscall6(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_CREATE,
		space, (uintptr_t)request, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_resource_grant_release(uint64_t grant) {
	return zero_syscall6(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_RELEASE,
		grant, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_resource_grant_root_open(
		uint64_t kind) {
	return zero_syscall6(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_ROOT_OPEN,
		kind, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_resource_grant_install(uint64_t process,
		uint64_t grant) {
	return zero_syscall6(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_INSTALL,
		process, grant, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_resource_grant_mmio_map(uint64_t grant,
		const zero_experimental_resource_grant_mmio_map_request_t *request) {
	return zero_syscall6(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_MMIO_MAP,
		grant, (uintptr_t)request, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_resource_grant_mmio_unmap(uint64_t grant,
		const zero_experimental_resource_grant_mmio_unmap_request_t *request) {
	return zero_syscall6(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_MMIO_UNMAP,
		grant, (uintptr_t)request, 0, 0, 0, 0);
}
