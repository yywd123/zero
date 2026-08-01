#pragma once

#include <kernel/syscall.h>

typedef struct syscall_descriptor_header {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
} syscall_descriptor_header_t;

int syscall_descriptor_copy_fixed(uintptr_t user_descriptor,
	void *out_descriptor, size_t fixed_size, uint16_t allowed_flags);
int syscall_descriptor_copy_fixed_version(uintptr_t user_descriptor,
	void *out_descriptor, size_t fixed_size, uint16_t expected_version,
	uint16_t allowed_flags);
