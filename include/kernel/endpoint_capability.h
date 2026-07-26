#pragma once

#include <kernel/endpoint.h>
#include <kernel/process.h>
#include <kernel/syscall.h>

int64_t endpoint_capability_create_syscall(process_t *process,
	uintptr_t user_descriptor);
int64_t endpoint_capability_send_syscall(process_t *process,
	cap_handle_t endpoint_handle, uintptr_t user_descriptor);
int endpoint_capability_receive_syscall(process_t *process,
	cap_handle_t endpoint_handle, uintptr_t user_descriptor);
int endpoint_capability_shutdown(process_t *process,
	cap_handle_t endpoint_handle, uint32_t flags);
int endpoint_capability_inspect_syscall(process_t *process,
	cap_handle_t endpoint_handle, uintptr_t user_descriptor);

#ifdef QEMU_INTEGRATION_TEST
int endpoint_test_v2_fault_transaction(process_t *installer,
	resource_account_t *account, process_t *owner, uint32_t fault_point);
#endif
