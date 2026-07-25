#pragma once

#include <kernel/process.h>
#include <kernel/syscall.h>

#include <mm/memory_slice.h>

int memory_slice_capability_create(process_t *process,
	cap_handle_t parent_handle, size_t offset, size_t length,
	uint32_t maximum_protections, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle);

int memory_slice_capability_create_descriptor(process_t *process,
	const syscall_memory_slice_create_descriptor_t *descriptor,
	cap_handle_t *out_handle);

/* Dispatcher-facing helper: copies and validates a V1 user descriptor. */
int64_t memory_slice_capability_create_syscall(process_t *process,
	uintptr_t user_descriptor);
