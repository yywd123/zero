#pragma once

#include <kernel/process.h>
#include <zero/experimental/call.h>

int64_t call_capability_submit_syscall(process_t *process,
	cap_handle_t endpoint_handle, uintptr_t user_descriptor);
int call_capability_receive_syscall(process_t *process,
	cap_handle_t endpoint_handle, uintptr_t user_descriptor);
int call_capability_reply_syscall(process_t *process,
	cap_handle_t reply_handle, uintptr_t user_descriptor);
int call_capability_completion_read_syscall(process_t *process,
	cap_handle_t completion_handle, uintptr_t user_descriptor);
int call_capability_cancel_syscall(process_t *process,
		cap_handle_t completion_handle);

#ifdef ZERO_HOST_TEST
typedef struct call_capability_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
	void (*receive_before_commit)(process_t *process);
} call_capability_test_backend_t;
void call_capability_set_test_backend(
	const call_capability_test_backend_t *backend);
#endif
