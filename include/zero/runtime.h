#pragma once

#include <zero/abi.h>
#include <service/spawn_v1.h>

typedef struct zero_spawn_v1_context {
	uint64_t resource_domain;
	uint64_t process_rights;
	uint32_t process_capability_flags;
	uint32_t process_policy_flags;
	uint64_t abi_identity;
	uintptr_t loader_staging_address;
	uint64_t loader_staging_memory;
	uint64_t bootstrap_memory;
	uint64_t bootstrap_allocation_size;
} zero_spawn_v1_context_t;

int64_t zero_syscall6(uint64_t number, uint64_t argument0,
	uint64_t argument1, uint64_t argument2, uint64_t argument3,
	uint64_t argument4, uint64_t argument5);

void *memcpy(void *destination, const void *source, size_t size);
void *memset(void *destination, int value, size_t size);

__attribute__((noreturn)) void process_exit(uint64_t status);

int64_t zero_memory_create(uint64_t size, uint64_t rights, uint64_t flags);
int64_t zero_memory_map(uint64_t memory, uintptr_t address,
	uint64_t protections);
int64_t zero_memory_protect(uint64_t memory, uint64_t protections);
int64_t zero_memory_seal(uint64_t memory, uint64_t offset, uint64_t size,
	uint64_t seals);
int64_t zero_memory_map_process(uint64_t memory, uint64_t process,
	uintptr_t address, uint64_t protections);
int64_t zero_memory_unmap(uint64_t memory);

int64_t zero_process_create_v2(
	const syscall_process_create_v2_descriptor_t *descriptor);
int64_t zero_process_wait(uint64_t process,
	syscall_process_wait_descriptor_t *descriptor);
int64_t zero_process_terminate(uint64_t process, int64_t status);
int64_t zero_process_inspect_v2(uint64_t process,
	syscall_process_inspect_v2_descriptor_t *descriptor);

int64_t zero_thread_create(
	const syscall_thread_create_descriptor_t *descriptor);
int64_t zero_thread_start(uint64_t thread);

int64_t zero_cap_close(uint64_t handle);
int64_t zero_cap_duplicate(uint64_t source, uint64_t rights, uint32_t flags);
int64_t zero_cap_derive(uint64_t source, uint64_t target_process,
	uint64_t rights, uint32_t flags, uint16_t expected_object_type);
int64_t zero_cap_revoke(uint64_t handle);

int64_t zero_memory_slice_create(
	const syscall_memory_slice_create_descriptor_t *descriptor);

int64_t zero_endpoint_create_v2(
	const syscall_endpoint_create_descriptor_v2_t *descriptor);
int64_t zero_endpoint_send(uint64_t endpoint,
	const syscall_endpoint_send_descriptor_t *descriptor);
int64_t zero_endpoint_receive(uint64_t endpoint,
	syscall_endpoint_receive_descriptor_t *descriptor);
int64_t zero_endpoint_shutdown(uint64_t endpoint, uint32_t flags);
int64_t zero_endpoint_inspect(uint64_t endpoint,
	syscall_endpoint_inspect_descriptor_t *descriptor);

int64_t zero_futex_wait(uint32_t *address, uint32_t expected, uint64_t flags,
	uint64_t deadline_ns, uint64_t wait_token);

extern const spawn_v1_ops_t zero_spawn_v1_syscall_ops;
