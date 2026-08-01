#pragma once

#include <stddef.h>
#include <stdint.h>

#include <zero/abi.h>

#define ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH 1U

#define ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE UINT64_C(0x7f000400)

#define ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE \
	ZERO_ABI_BIT(7)
#define ZERO_EXPERIMENTAL_MEMORY_SLICE_RIGHT_MASK \
	(CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

typedef struct zero_experimental_memory_slice_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t parent_memory;
	uint64_t offset;
	uint64_t length;
	uint32_t maximum_protections;
	uint32_t capability_flags;
	uint64_t rights;
} zero_experimental_memory_slice_create_descriptor_t;

#define ZERO_EXPERIMENTAL_MEMORY_SLICE_CREATE_DESCRIPTOR_SIZE 56U

static_assert(sizeof(zero_experimental_memory_slice_create_descriptor_t)
	== ZERO_EXPERIMENTAL_MEMORY_SLICE_CREATE_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_memory_slice_create_descriptor_t,
	parent_memory) == 16);
static_assert(offsetof(zero_experimental_memory_slice_create_descriptor_t,
	rights) == 48);
