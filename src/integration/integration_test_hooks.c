#include "integration_test_hooks.h"

#include <kernel/integration_test.h>

bool integration_test_syscall_override(struct intr_regs_frame *frame) {
	return integration_test_wait_syscall_override(frame);
}

void qemu_test_sched_commit_hook(void) {
	integration_test_scheduler_commit();
}

void qemu_test_address_space_last_release_hook(void) {
	integration_test_address_space_last_release();
}

void qemu_test_formal_wait_callback_hook(bool dependency) {
	integration_test_wait_formal_callback(dependency);
}

void qemu_test_interrupt_eoi_hook(uint8_t vector) {
	integration_test_device_interrupt_eoi(vector);
}

void qemu_test_thread_create_fault_arm(uint32_t point) {
	integration_test_thread_fault_arm(point);
}

bool qemu_test_thread_create_fault(uint32_t point, struct process *process) {
	return integration_test_thread_fault(point, process);
}

#if ZERO_DEVICE_V1_REGRESSION
void qemu_test_synthetic_accept_hook(struct process *process,
		uint64_t proposal_handle, bool consumed) {
	integration_test_device_regression_synthetic_accept(process, proposal_handle,
		consumed);
}
#endif
