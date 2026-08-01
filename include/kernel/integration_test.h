#pragma once

#ifdef QEMU_INTEGRATION_TEST
#define TEST_INJECT_BOUNDARY BIT(0)
#define TEST_INJECT_SCHED_PREPARE BIT(1)
#define TEST_INJECT_SCHED_COMMIT BIT(2)
#define TEST_INJECT_AHCI_CMD_TABLE_ALLOC BIT(3)
#define TEST_INJECT_AHCI_IDENTIFY_ALLOC BIT(4)
#define TEST_INJECT_AHCI_POST_SUBMIT_TIMEOUT BIT(5)
#define TEST_INJECT_SCHED_BLOCKED_CANCEL BIT(6)
#define TEST_INJECT_AP_PARTIAL_START_FATAL BIT(7)
#define TEST_INJECT_AHCI_SKIP_QUIESCE_FAILURE BIT(8)

#define TEST_THREAD_CREATE_FAULT_KERNEL_STACK 1U
#define TEST_THREAD_CREATE_FAULT_PROCESS_DYING 2U

#define PHASE4_FAULT_RESOURCE_CHILD_QUOTA BIT(0)
#define PHASE4_FAULT_RESOURCE_PROCESS_QUOTA BIT(1)
#define PHASE4_FAULT_THREAD_STACK BIT(2)
#define PHASE4_FAULT_THREAD_REVALIDATE BIT(3)
#define PHASE4_FAULT_THREAD_CAP_INSTALL BIT(4)
#define PHASE4_FAULT_ENDPOINT_DOMAIN BIT(5)
#define PHASE4_FAULT_ENDPOINT_OWNER_BIND BIT(6)
#define PHASE4_FAULT_ENDPOINT_CAP_INSTALL BIT(7)
#define PHASE4_FAULT_WAIT_TARGET_DEATH BIT(8)
#define PHASE4_FAULT_WAIT_REVOKE BIT(9)
#define PHASE4_FAULT_EXPECTED ((1U << 10) - 1)

#define TEST_ENDPOINT_FAULT_DOMAIN 1U
#define TEST_ENDPOINT_FAULT_OWNER_BIND 2U
#define TEST_ENDPOINT_FAULT_CAP_INSTALL 3U

struct intr_regs_frame;
struct process;

[[noreturn]] void integration_test_run(void);
void integration_test_inject(uint32_t point);
void qemu_test_sched_commit_hook(void);
void qemu_test_address_space_last_release_hook(void);
void qemu_test_interrupt_eoi_hook(uint8_t vector);
void qemu_test_formal_wait_callback_hook(bool dependency);
void qemu_test_synthetic_accept_hook(struct process *process,
	uint64_t proposal_handle, bool consumed);
void qemu_test_thread_create_fault_arm(uint32_t point);
bool qemu_test_thread_create_fault(uint32_t point, struct process *process);
void qemu_test_phase4_fault_hit(uint32_t point);
uint32_t qemu_test_phase4_fault_hits(void);
bool integration_test_syscall_override(struct intr_regs_frame *frame);
[[noreturn]] void integration_test_panic_exit(void);
#endif
