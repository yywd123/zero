#pragma once

#include <service/registry_v1.h>
#include <zero/runtime.h>

#define ZERO_REGISTRY_V1_ENDPOINT_MAX_QUEUE_DEPTH 64U
#define ZERO_REGISTRY_V1_ENDPOINT_MAX_INLINE_BYTES 256U
#define ZERO_REGISTRY_V1_ENDPOINT_MAX_ATTACHMENTS 8U
#define ZERO_REGISTRY_V1_ENDPOINT_MAX_QUEUED_INLINE_BYTES (16U * 1024U)
#define ZERO_REGISTRY_V1_ENDPOINT_MAX_SLICE_BYTES_PER_MESSAGE \
	(4ULL * 1024ULL * 1024ULL)
#define ZERO_REGISTRY_V1_ENDPOINT_MAX_QUEUED_SLICE_BYTES \
	(256ULL * 1024ULL * 1024ULL)

#define ZERO_REGISTRY_V1_BRANCH_SOURCE_RIGHTS \
	(CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE | CAP_RIGHT_CLOSE)
#define ZERO_REGISTRY_V1_BRANCH_SOURCE_FLAGS \
	(CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE)
#define ZERO_REGISTRY_V1_PUBLICATION_SOURCE_FLAGS \
	(CAP_ENTRY_TRANSFERABLE | CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE)
#define ZERO_REGISTRY_V1_RESULT_TARGET_RIGHTS \
	(CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE)
#define ZERO_REGISTRY_V1_MAX_PENDING_ROLLBACK_CLOSE 48U

typedef int64_t (*zero_registry_v1_syscall_fn)(void *opaque, uint64_t number,
	uint64_t argument0, uint64_t argument1, uint64_t argument2,
	uint64_t argument3, uint64_t argument4, uint64_t argument5);

typedef struct zero_registry_v1_endpoint_limits {
	uint32_t queue_depth;
	uint32_t maximum_inline_bytes;
	uint16_t maximum_attachments;
	uint16_t reserved;
	uint32_t maximum_queued_inline_bytes;
	uint64_t maximum_queued_slice_bytes;
	uint64_t maximum_slice_bytes_per_message;
} zero_registry_v1_endpoint_limits_t;

typedef struct zero_registry_v1_publication_endpoint_plan {
	syscall_endpoint_create_descriptor_v2_t listener;
	syscall_endpoint_create_descriptor_v2_t lease;
	uint64_t provider_listener_rights;
	uint32_t provider_listener_flags;
	uint64_t provider_lease_rights;
	uint32_t provider_lease_flags;
} zero_registry_v1_publication_endpoint_plan_t;

typedef struct zero_registry_v1_backend {
	registry_v1_worker_backend_t worker;
	zero_registry_v1_syscall_fn syscall;
	void *syscall_opaque;
	uintptr_t result_scratch_address;
	size_t result_scratch_capacity;
	uint64_t result_source;
	uint64_t result_memory;
	uint64_t result_allocation_size;
	uint64_t rollback_close_pending[ZERO_REGISTRY_V1_MAX_PENDING_ROLLBACK_CLOSE];
	bool result_memory_mapped;
	bool result_memory_sealed;
} zero_registry_v1_backend_t;

void zero_registry_v1_backend_init(zero_registry_v1_backend_t *backend,
	zero_registry_v1_syscall_fn syscall, void *syscall_opaque,
	uintptr_t result_scratch_address, size_t result_scratch_capacity);

int zero_registry_v1_publication_endpoint_plan(
	uint64_t resource_domain, uint64_t target_process,
	const zero_registry_v1_endpoint_limits_t *listener_limits,
	zero_registry_v1_publication_endpoint_plan_t *out_plan);
