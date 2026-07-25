#pragma once

#include <kernel/process.h>
#include <kernel/wait.h>
#include <utils/list.h>

#define FUTEX_BUCKET_COUNT 64U
#define FUTEX_BUCKET_MAX_WAITERS 256U
#define FUTEX_ADDRESS_SPACE_MAX_WAITERS 256U

typedef struct futex_invalidation_batch {
	list_node_t waiters;
} futex_invalidation_batch_t;

void futex_init(void);
int64_t futex_wait_syscall(process_t *process, uintptr_t user_address,
	uint64_t expected, uint64_t flags, uint64_t deadline_ns,
	uint64_t token_handle, uint64_t reserved);
int64_t futex_wake_syscall(process_t *process, uintptr_t user_address,
	uint64_t maximum_count, uint64_t flags);

void futex_invalidation_batch_init(futex_invalidation_batch_t *batch);
void futex_address_space_invalidate_locked(address_space_t *address_space,
	uintptr_t start, size_t size, wait_result_t result,
	futex_invalidation_batch_t *batch);
void futex_invalidation_complete(futex_invalidation_batch_t *batch);

#ifdef ZERO_HOST_TEST
typedef struct futex_test_backend {
	int (*load)(address_space_t *address_space, uintptr_t address,
		uint32_t *value);
	void (*wake)(void *context, wait_result_t result);
} futex_test_backend_t;
void futex_set_test_backend(const futex_test_backend_t *backend);
uint32_t futex_test_hash(uint64_t identity, uintptr_t address);
bool futex_test_key_equal(uint64_t first_identity, uintptr_t first_address,
	uint64_t second_identity, uintptr_t second_address);
#endif
