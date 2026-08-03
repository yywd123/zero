#pragma once

#include <service/experimental/spawn.h>

typedef struct zero_spawn_context {
	uint64_t resource_domain;
	uint64_t process_rights;
	uint32_t process_capability_flags;
	uint32_t process_policy_flags;
	uint64_t thread_rights;
	uint32_t thread_capability_flags;
	uint32_t reserved;
	uint64_t abi_identity;
	uintptr_t loader_staging_address;
	uint64_t loader_staging_memory;
	uint64_t bootstrap_memory;
	uint64_t bootstrap_allocation_size;
} zero_spawn_context_t;

extern const spawn_ops_t zero_spawn_syscall_ops;
extern const spawn_ops_t zero_spawn_syscall_nonblocking_ops;
