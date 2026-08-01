#pragma once

struct intr_regs_frame;

bool regression_syscall_dispatch(struct intr_regs_frame *frame);
void regression_init(void);
void regression_reap(size_t budget);
