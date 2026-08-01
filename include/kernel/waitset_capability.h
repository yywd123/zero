#pragma once

#include <kernel/process.h>

int64_t waitset_capability_create_syscall(process_t *process,
	uintptr_t user_descriptor);
int waitset_capability_add_syscall(process_t *process, cap_handle_t waitset,
	uintptr_t user_descriptor);
int waitset_capability_delete_syscall(process_t *process,
	cap_handle_t waitset, uint64_t registration_id);
int waitset_capability_wait_syscall(process_t *process, cap_handle_t waitset,
	uintptr_t user_descriptor);
