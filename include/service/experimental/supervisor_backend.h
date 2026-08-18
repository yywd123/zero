#pragma once

#include <service/experimental/supervisor_runtime.h>

/* Package-internal Spawn/Registry composition API; not independently versioned. */

typedef int64_t (*zero_experimental_supervisor_syscall_fn)(void *opaque,
	uint64_t number, uint64_t argument0, uint64_t argument1,
	uint64_t argument2, uint64_t argument3, uint64_t argument4,
	uint64_t argument5);

typedef struct zero_experimental_supervisor_backend {
	zero_experimental_supervisor_syscall_fn syscall;
	void *syscall_opaque;
} zero_experimental_supervisor_backend_t;

void zero_experimental_supervisor_backend_init(
	zero_experimental_supervisor_backend_t *backend,
	zero_experimental_supervisor_syscall_fn syscall, void *syscall_opaque);
int zero_experimental_supervisor_process_wait_poll(void *context,
	uint64_t process_handle, supervisor_runtime_token_t token,
	uint64_t wait_generation,
	supervisor_exit_record_t *out_record);
