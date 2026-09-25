#pragma once

#include <zero/abi.h>
#include <zero/experimental/capability.h>
#include <zero/experimental/clock.h>
#include <zero/experimental/debug.h>
#include <zero/experimental/execution.h>
#include <zero/experimental/memory_object.h>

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
int64_t zero_memory_unmap(uint64_t memory);

int64_t zero_cap_close(uint64_t handle);
int64_t zero_cap_duplicate(uint64_t source, uint64_t rights, uint32_t flags);
int64_t zero_cap_derive(uint64_t source, uint64_t target_process,
	uint64_t rights, uint32_t flags, uint16_t expected_object_type);
int64_t zero_cap_revoke(uint64_t handle);
