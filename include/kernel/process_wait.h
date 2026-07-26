#pragma once

#include <kernel/process.h>

int process_wait_syscall(process_t *caller, cap_handle_t process_handle,
	uintptr_t user_descriptor);
