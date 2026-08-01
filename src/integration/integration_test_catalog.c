#include "integration_test_catalog.h"

#include <kernel/integration_test.h>
#include <kernel/log.h>

extern const integration_test_suite_t integration_test_common_suite;
extern const integration_test_suite_t integration_test_process_suite;
extern const integration_test_suite_t integration_test_thread_suite;
extern const integration_test_suite_t integration_test_futex_suite;
extern const integration_test_suite_t integration_test_endpoint_suite;
extern const integration_test_suite_t integration_test_wait_operation_suite;
extern const integration_test_suite_t integration_test_wqueue_suite;
extern const integration_test_suite_t integration_test_memory_suite;
extern const integration_test_suite_t integration_test_address_space_suite;
extern const integration_test_suite_t integration_test_capability_suite;
extern const integration_test_suite_t integration_test_scheduler_suite;
extern const integration_test_suite_t integration_test_registry_suite;
extern const integration_test_suite_t integration_test_device_suite;
extern const integration_test_suite_t integration_test_console_allocator_suite;
extern const integration_test_suite_t integration_test_waitset_suite;
extern const integration_test_suite_t integration_test_call_completion_suite;
#if ZERO_DEVICE_V1_REGRESSION
extern const integration_test_suite_t integration_test_device_regression_suite;
#endif

__maybe_unused static const integration_test_suite_t *const active_suites[] = {
	&integration_test_common_suite,
	&integration_test_process_suite,
	&integration_test_thread_suite,
	&integration_test_futex_suite,
	&integration_test_endpoint_suite,
	&integration_test_wait_operation_suite,
	&integration_test_wqueue_suite,
	&integration_test_memory_suite,
	&integration_test_address_space_suite,
	&integration_test_capability_suite,
	&integration_test_scheduler_suite,
	&integration_test_registry_suite,
	&integration_test_device_suite,
	&integration_test_console_allocator_suite,
};

__maybe_unused static const char *const active_order[] = {
	"smoke", "thread_context", "process_wait", "common_abi",
	"process_wait_dead_terminate", "process_wait_revoke_terminate",
	"phase4_registry", "phase4_faults", "copy_to_user",
	"phase3_nonblocking", "futex_abi", "futex_fifo_count",
	"futex_unmap_remap", "futex_as_isolation", "futex_death_cleanup",
	"endpoint_blocking", "endpoint_owner_exit",
	"active_epoch1_vga_resident_revoke",
	"active_epoch1_com2_irq_revoke", "active_epoch1_owner_death",
	"lifetime_debt_finalizer", "kernel_half_fault", "sealed_write",
	"nx_stack_exec", "self_unmap_return", "self_stack_return", "ud", "gp",
	"multithread", "remote_stop", "thread_reap_resident", "remote_tlb",
	"cooperative_tlb", "capability_probe", "mapped_cap_exit",
	"remote_map_gate", "protect_rollback", "memory_op_gate",
	"inert_terminate", "inert_cap_close", "start_revalidate",
	"cap_install_fail", "thread_create_unwind", "dead_inspect",
	"as_last_release", "sched_commit_exit", "wait_early_wake",
	"wait_token_cancel", "wait_token_terminate", "wqueue_blocked",
	"wqueue_lifecycle", "sparse_pt_reclaim", "pt_alloc_rollback",
	"large_pt_translate", "allocator_reclaim", "console_lifecycle",
};

__maybe_unused static bool active_profile_pass(void) {
	uint32_t hits = qemu_test_phase4_fault_hits();
	bool passed = hits == PHASE4_FAULT_EXPECTED;
	printk("phase4-fault-gate: qemu hook_hits=%x expected=%x %s\n",
		hits, PHASE4_FAULT_EXPECTED, passed ? "PASS" : "FAIL");
	return passed;
}

#if defined(QEMU_WAITSET_ONLY)
static const integration_test_suite_t *const selected_suites[] = {
	&integration_test_waitset_suite,
};
#define PROFILE_NAME "phase6-waitset"
#define PROFILE_ORDER NULL
#define PROFILE_ORDER_COUNT 0
#define PROFILE_FINAL_PASS NULL
#elif defined(QEMU_CALL_COMPLETION_ONLY)
static const integration_test_suite_t *const selected_suites[] = {
	&integration_test_call_completion_suite,
};
#define PROFILE_NAME "phase6-call-completion"
#define PROFILE_ORDER NULL
#define PROFILE_ORDER_COUNT 0
#define PROFILE_FINAL_PASS NULL
#elif defined(QEMU_WAIT_OPERATION_ONLY)
static const integration_test_suite_t *const selected_suites[] = {
	&integration_test_wait_operation_suite,
};
static const char *const selected_order[] = {
	"process_wait_dead_terminate", "process_wait_revoke_terminate",
};
#define PROFILE_NAME "wait-operation-only"
#define PROFILE_ORDER selected_order
#define PROFILE_ORDER_COUNT (sizeof(selected_order) / sizeof(selected_order[0]))
#define PROFILE_FINAL_PASS NULL
#elif defined(QEMU_ENDPOINT_ONLY)
static const integration_test_suite_t *const selected_suites[] = {
	&integration_test_endpoint_suite,
};
static const char *const selected_order[] = {
	"endpoint_blocking", "endpoint_owner_exit",
};
#define PROFILE_NAME "endpoint-only"
#define PROFILE_ORDER selected_order
#define PROFILE_ORDER_COUNT (sizeof(selected_order) / sizeof(selected_order[0]))
#define PROFILE_FINAL_PASS NULL
#elif defined(QEMU_ACTIVE_DEVICE_ONLY)
static const integration_test_suite_t *const selected_suites[] = {
	&integration_test_device_suite,
};
static const char *const selected_order[] = {
	"active_epoch1_vga_resident_revoke", "active_epoch1_com2_irq_revoke",
	"active_epoch1_owner_death",
};
#define PROFILE_NAME "active-device-only"
#define PROFILE_ORDER selected_order
#define PROFILE_ORDER_COUNT (sizeof(selected_order) / sizeof(selected_order[0]))
#define PROFILE_FINAL_PASS NULL
#elif ZERO_DEVICE_V1_REGRESSION
static const integration_test_suite_t *const selected_suites[] = {
	&integration_test_device_regression_suite,
};
#define PROFILE_NAME "device-v1-regression"
#define PROFILE_ORDER NULL
#define PROFILE_ORDER_COUNT 0
#define PROFILE_FINAL_PASS NULL
#else
#define selected_suites active_suites
#define PROFILE_NAME "active"
#define PROFILE_ORDER active_order
#define PROFILE_ORDER_COUNT (sizeof(active_order) / sizeof(active_order[0]))
#define PROFILE_FINAL_PASS active_profile_pass
#endif

static const integration_test_profile_t selected_profile = {
	.name = PROFILE_NAME,
	.suites = selected_suites,
	.suite_count = sizeof(selected_suites) / sizeof(selected_suites[0]),
	.ordered_test_names = PROFILE_ORDER,
	.ordered_test_count = PROFILE_ORDER_COUNT,
	.final_pass = PROFILE_FINAL_PASS,
};

const integration_test_profile_t *integration_test_catalog_selected_profile(void) {
	return &selected_profile;
}
