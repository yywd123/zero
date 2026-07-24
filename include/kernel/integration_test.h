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

struct intr_regs_frame;

[[noreturn]] void integration_test_run(void);
void integration_test_inject(uint32_t point);
void qemu_test_sched_commit_hook(void);
void qemu_test_address_space_last_release_hook(void);
bool integration_test_syscall_override(struct intr_regs_frame *frame);
[[noreturn]] void integration_test_panic_exit(void);
#endif
