#pragma once

#include <stdint.h>

struct intr_regs_frame;

bool integration_test_syscall_transport_dispatch(
	struct intr_regs_frame *frame);
