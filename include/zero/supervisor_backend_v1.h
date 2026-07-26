#pragma once

#include <service/supervisor_runtime_v1.h>

typedef int64_t (*zero_supervisor_v1_syscall_fn)(void *opaque,
	uint64_t number, uint64_t argument0, uint64_t argument1,
	uint64_t argument2, uint64_t argument3, uint64_t argument4,
	uint64_t argument5);

typedef struct zero_supervisor_v1_backend {
	zero_supervisor_v1_syscall_fn syscall;
	void *syscall_opaque;
} zero_supervisor_v1_backend_t;

void zero_supervisor_v1_backend_init(zero_supervisor_v1_backend_t *backend,
	zero_supervisor_v1_syscall_fn syscall, void *syscall_opaque);
int zero_supervisor_v1_process_wait_poll(void *context,
	uint64_t process_handle, supervisor_runtime_v1_token_t token,
	syscall_process_exit_record_t *out_record);
