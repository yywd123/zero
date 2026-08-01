#include <kernel/regression_hook.h>

__attribute__((weak)) bool regression_syscall_dispatch(
		struct intr_regs_frame *frame) {
	(void)frame;
	return false;
}

__attribute__((weak)) void regression_init(void) {
}

__attribute__((weak)) void regression_reap(size_t budget) {
	(void)budget;
}
