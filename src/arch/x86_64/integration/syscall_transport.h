#pragma once

#include <stdint.h>

struct intr_regs_frame;

typedef bool (*integration_test_yield_override_t)(int64_t *result);

bool integration_test_syscall_transport_dispatch(
	struct intr_regs_frame *frame,
	integration_test_yield_override_t yield_override);
