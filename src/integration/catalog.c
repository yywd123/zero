#include <integration/catalog.h>
#include <integration/manifest.h>

#include <kernel/integration_test.h>
#include <kernel/log.h>

extern const integration_test_suite_t integration_test_common_suite;
extern const integration_test_suite_t integration_test_process_suite;
extern const integration_test_suite_t integration_test_thread_suite;
extern const integration_test_suite_t integration_test_futex_suite;
extern const integration_test_suite_t integration_test_endpoint_suite;
extern const integration_test_suite_t integration_test_wait_operation_suite;
extern const integration_test_suite_t integration_test_memory_suite;
extern const integration_test_suite_t integration_test_address_space_suite;
extern const integration_test_suite_t integration_test_capability_suite;
extern const integration_test_suite_t integration_test_scheduler_suite;
extern const integration_test_suite_t integration_test_registry_suite;
extern const integration_test_suite_t integration_test_lifetime_suite;
extern const integration_test_suite_t integration_test_waitset_suite;
extern const integration_test_suite_t integration_test_call_completion_suite;
extern const integration_test_suite_t integration_test_root_bootstrap_suite;
extern const integration_test_suite_t integration_test_vtd_fault_suite;
extern const integration_test_suite_t integration_test_vtd_fault_fatal_suite;
extern const integration_test_suite_t integration_test_xhci_probe_suite;

__maybe_unused static const integration_test_suite_t *const active_suites[] = {
	&integration_test_common_suite,
	&integration_test_process_suite,
	&integration_test_thread_suite,
	&integration_test_futex_suite,
	&integration_test_endpoint_suite,
	&integration_test_wait_operation_suite,
	&integration_test_memory_suite,
	&integration_test_address_space_suite,
	&integration_test_capability_suite,
	&integration_test_scheduler_suite,
	&integration_test_registry_suite,
	&integration_test_lifetime_suite,
};

__maybe_unused static const char *const active_order[] = {
	"thread_control_reclaim",
	"ownership_reclaim", "supervisor_child_fault_reclaim",
	"syscall_frame_reclaim",
	"process_wait_dead_terminate", "process_wait_revoke_terminate",
	"phase4_registry", "phase4_faults", "copyout_reclaim",
	"futex_fifo_count",
	"futex_unmap_remap", "futex_as_isolation", "futex_death_cleanup",
	"endpoint_blocking", "endpoint_owner_exit",
	"lifetime_debt_finalizer", "fault_dead_reclaim", "sealed_fault_reclaim",
	"nx_fault_reclaim", "self_unmap_reclaim", "self_stack_reclaim",
	"ud_fault_reclaim", "gp_fault_reclaim",
	"multithread", "remote_stop", "thread_reap_resident", "remote_tlb",
	"cooperative_tlb", "capability_probe", "mapped_cap_exit",
	"remote_map_gate", "protect_rollback", "memory_op_gate",
	"create_quota",
	"inert_terminate", "inert_cap_close", "start_revalidate",
	"cap_install_fail", "thread_create_unwind", "dead_inspect",
	"as_last_release", "sched_commit_exit", "wait_early_wake",
	"wait_token_cancel", "wait_token_terminate",
	"sparse_pt_reclaim", "pt_alloc_rollback",
	"large_pt_translate", "2m_leaf_map_unmap", "firmware_window_map",
};

__maybe_unused static bool active_profile_pass(void) {
	uint32_t hits = integration_test_phase4_fault_hits();
	bool passed = hits == PHASE4_FAULT_EXPECTED;
	printk("phase4-fault-gate: qemu hook_hits=%x expected=%x %s\n",
		hits, PHASE4_FAULT_EXPECTED, passed ? "PASS" : "FAIL");
	return passed;
}

static const integration_test_suite_t *const waitset_suites[] = {
	&integration_test_waitset_suite,
};
static const integration_test_suite_t *const call_completion_suites[] = {
	&integration_test_call_completion_suite,
};
static const integration_test_suite_t *const vtd_fault_suites[] = {
	&integration_test_vtd_fault_suite,
};
static const integration_test_profile_t vtd_fault_profile = {
	.name = "vtd-fault-only",
	.suites = vtd_fault_suites,
	.suite_count = sizeof(vtd_fault_suites) / sizeof(vtd_fault_suites[0]),
};
static const integration_test_suite_t *const vtd_fault_fatal_suites[] = {
	&integration_test_vtd_fault_fatal_suite,
};
static const integration_test_profile_t vtd_fault_fatal_profile = {
	.name = "vtd-fault-fatal-only",
	.suites = vtd_fault_fatal_suites,
	.suite_count = sizeof(vtd_fault_fatal_suites)
		/ sizeof(vtd_fault_fatal_suites[0]),
};
static const integration_test_suite_t *const xhci_probe_suites[] = {
	&integration_test_xhci_probe_suite,
};
static const integration_test_profile_t xhci_probe_profile = {
	.name = "xhci-probe-only",
	.suites = xhci_probe_suites,
	.suite_count = sizeof(xhci_probe_suites)
		/ sizeof(xhci_probe_suites[0]),
};
static const integration_test_suite_t *const wait_operation_suites[] = {
	&integration_test_wait_operation_suite,
};
static const char *const wait_operation_order[] = {
	"process_wait_dead_terminate", "process_wait_revoke_terminate",
};
static const integration_test_suite_t *const endpoint_suites[] = {
	&integration_test_endpoint_suite,
};
static const char *const endpoint_order[] = {
	"endpoint_blocking", "endpoint_owner_exit",
};
#define PROFILE(name_value, suites_value, order_value, final_pass_value) \
	{ \
		.name = name_value, \
		.suites = suites_value, \
		.suite_count = sizeof(suites_value) / sizeof((suites_value)[0]), \
		.ordered_test_names = order_value, \
		.ordered_test_count = sizeof(order_value) / sizeof((order_value)[0]), \
		.final_pass = final_pass_value, \
	}

static const integration_test_profile_t active_profile =
	PROFILE("active", active_suites, active_order, active_profile_pass);
static const integration_test_profile_t endpoint_profile =
	PROFILE("endpoint-only", endpoint_suites, endpoint_order, NULL);
static const integration_test_profile_t wait_operation_profile =
	PROFILE("wait-operation-only", wait_operation_suites, wait_operation_order, NULL);
static const integration_test_profile_t waitset_profile = {
	.name = "phase6-waitset",
	.suites = waitset_suites,
	.suite_count = sizeof(waitset_suites) / sizeof(waitset_suites[0]),
};
static const integration_test_suite_t *const root_bootstrap_suites[] = {
	&integration_test_root_bootstrap_suite,
};
static const integration_test_profile_t root_bootstrap_profile = {
	.name = "root-bootstrap-only", .suites = root_bootstrap_suites,
	.suite_count = sizeof(root_bootstrap_suites) / sizeof(root_bootstrap_suites[0]),
};

static const integration_test_profile_t call_completion_profile = {
	.name = "phase6-call-completion",
	.suites = call_completion_suites,
	.suite_count = sizeof(call_completion_suites) / sizeof(call_completion_suites[0]),
};

const integration_test_profile_t *integration_test_catalog_selected_profile(void) {
	const integration_test_runtime_config_t *config =
		integration_test_runtime_config();
	if(!config) return NULL;
	switch(config->profile_id) {
		case INTEGRATION_TEST_PROFILE_ROOT_BOOTSTRAP:
			return &root_bootstrap_profile;
		case INTEGRATION_TEST_PROFILE_ACTIVE:
			return &active_profile;
		case INTEGRATION_TEST_PROFILE_ENDPOINT:
			return &endpoint_profile;
		case INTEGRATION_TEST_PROFILE_WAIT_OPERATION:
			return &wait_operation_profile;
		case INTEGRATION_TEST_PROFILE_WAITSET:
			return &waitset_profile;
		case INTEGRATION_TEST_PROFILE_CALL_COMPLETION:
			return &call_completion_profile;
		case INTEGRATION_TEST_PROFILE_VTD_FAULT:
			return &vtd_fault_profile;
		case INTEGRATION_TEST_PROFILE_VTD_FAULT_FATAL:
			return &vtd_fault_fatal_profile;
		case INTEGRATION_TEST_PROFILE_XHCI_PROBE:
			return &xhci_probe_profile;
		default:
			return NULL;
	}
}
