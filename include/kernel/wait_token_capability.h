#pragma once

#include <kernel/process.h>
#include <kernel/syscall.h>
#include <kernel/wait_token.h>

int wait_token_capability_create(process_t *process, uint64_t rights,
	uint32_t flags, cap_handle_t *out_handle);
int wait_token_capability_create_descriptor(process_t *process,
	const syscall_wait_token_create_descriptor_t *descriptor,
	cap_handle_t *out_handle);

/* Dispatcher-facing helpers. Bind is used by blocking syscall adapters. */
int64_t wait_token_capability_create_syscall(process_t *process,
	uintptr_t user_descriptor);
int wait_token_capability_bind(process_t *process, cap_handle_t handle,
	wait_token_object_t **out_token);
int wait_token_capability_lookup_bind(process_t *process, cap_handle_t handle,
	wait_token_object_t **out_token);
int wait_token_capability_bind_lookup(wait_token_object_t *token);
int wait_token_capability_cancel(process_t *process, cap_handle_t handle);
