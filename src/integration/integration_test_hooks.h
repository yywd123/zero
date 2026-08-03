#pragma once

#include <stdbool.h>
#include <stdint.h>

struct intr_regs_frame;
struct address_space;
struct process;
struct thread;

bool integration_test_wait_syscall_override(struct intr_regs_frame *frame);
void integration_test_inject(uint32_t point);
[[noreturn]] void integration_test_panic_exit(void);
void integration_test_wait_formal_callback(bool dependency);
void integration_test_scheduler_commit(void);
void integration_test_address_space_last_release(void);
void integration_test_thread_fault_arm(uint32_t point);
bool integration_test_thread_fault(uint32_t point, struct process *process);
void integration_test_device_interrupt_eoi(uint8_t vector);
void integration_test_device_init(void);
void integration_test_device_residency_enter(struct thread *owner_thread,
	struct address_space *address_space);
void integration_test_device_residency_leave(void);
uint32_t integration_test_device_residency_cpu(void);
uint64_t integration_test_device_residency_generation(void);
#if ZERO_DEVICE_V1_REGRESSION
void integration_test_device_regression_synthetic_accept(struct process *process,
	uint64_t proposal_handle, bool consumed);
#endif
