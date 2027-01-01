#include <stdio.h>

#include <kernel/meta.h>

#include "test.h"

bool memutils_test(void);
bool efi_initrd_path_test(void);
bool efi_load_file2_test(void);
bool buddy_test(void);
bool atomic_test(void);
bool capability_handle_test(void);
bool capability_batch_test(void);
bool capability_derivation_test(void);
bool sort_test(void);
bool acpi_test(void);
bool bootstrap_attachment_test(void);
bool firmware_fact_test(void);
bool device_graph_test(void);
bool dmar_test(void);
bool vtd_test(void);
bool vtd_allowing_test(void);
bool vtd_allowing_domain_test(void);
bool vtd_allowing_runtime_test(void);
bool cache_test(void);
bool boot_cmdline_test(void);
bool boot_env_test(void);
bool early_pagetable_test(void);
bool integration_manifest_test(void);
bool smoke_supervisor_plan_test(void);
bool pci_test(void);
bool pmem_test(void);
bool log_format_test(void);
bool syscall_abi_test(void);
bool clocksource_test(void);
bool quota_account_test(void);
bool quota_domain_test(void);
bool wait_operation_test(void);
bool waitset_core_test(void);
bool waitset_private_test(void);
bool call_completion_test(void);
bool deadline_test(void);
bool cpu_start_coverage_test(void);
bool wait_token_test(void);
bool memory_slice_test(void);
bool endpoint_test(void);
bool capability_adapter_test(void);
bool futex_test(void);
bool registry_wire_v1_and_core_test(void);
bool phase4_fault_gate_test(void);
bool native_image_wire_v1_test(void);
bool spawn_test(void);
bool supervisor_runtime_test(void);
bool resource_grant_test(void);
bool resource_grant_irq_test(void);
bool irq_route_test(void);
bool irq_route_msix_test(void);
bool irq_route_msix_pci_test(void);
bool dma_iova_test(void);
bool dma_domain_test(void);
bool dma_object_test(void);
bool dma_revoke_test(void);
bool dma_domain_revoke_test(void);
bool dma_mapping_test(void);
bool xhci_profile_test(void);
bool lifetime_anchor_test(void);
bool external_vector_test(void);
bool address_space_mapping_test(void);
bool firmware_memory_test(void);
bool firmware_window_test(void);
bool pci_window_test(void);
bool user_output_transaction_test(void);
bool diagnostic_record_test(void);
bool formatted_message_record_test(void);
bool fatal_capture_test(void);
bool boot_nonce_test(void);
bool root_bundle_index_test(void);
bool root_bundle_import_test(void);
bool root_bundle_import_transaction_test(void);
bool root_main_terminal_test(void);

typedef bool (*test_function_t)(void);

typedef struct {
	const char *name;
	test_function_t run;
} test_suite_t;

int main(int argc, char **argv) {
	(void)argc;
	(void)argv;

	const test_suite_t suites[] = {
		{"memutils", memutils_test},
		{"root main actual terminal", root_main_terminal_test},
		{"buddy", buddy_test},
		{"atomic", atomic_test},
		{"capability handle", capability_handle_test},
		{"capability batch escrow", capability_batch_test},
		{"capability derivation depth", capability_derivation_test},
		{"sort", sort_test},
		{"ACPI bounds", acpi_test},
		{"bootstrap attachment list", bootstrap_attachment_test},
		{"firmware typed facts", firmware_fact_test},
		{"device graph", device_graph_test},
		{"DMAR topology and capability", dmar_test},
		{"VT-d activation plan", vtd_test},
		{"VT-d allowing table", vtd_allowing_test},
		{"VT-d allowing domain", vtd_allowing_domain_test},
		{"VT-d allowing runtime", vtd_allowing_runtime_test},
		{"x86 cache writeback", cache_test},
		{"external IRQ vector allocator", external_vector_test},
		{"address-space mapping lifetime", address_space_mapping_test},
		{"firmware memory ledger", firmware_memory_test},
		{"firmware window", firmware_window_test},
		{"PCI config window model", pci_window_test},
		{"bounded user output transaction", user_output_transaction_test},
		{"boot command line", boot_cmdline_test},
		{"boot environment", boot_env_test},
		{"efi initrd media path", efi_initrd_path_test},
		{"efi load file2 capture", efi_load_file2_test},
		{"early firmware page-table projection", early_pagetable_test},
		{"integration runtime manifest", integration_manifest_test},
		{"integration smoke supervisor plan", smoke_supervisor_plan_test},
		{"driver: PCI", pci_test},
		{"physical memory map", pmem_test},
		{"log formatting", log_format_test},
		{"structured diagnostic record", diagnostic_record_test},
		{"formatted message record", formatted_message_record_test},
		{"per-CPU fatal capture", fatal_capture_test},
		{"guest boot nonce", boot_nonce_test},
		{"root bundle index", root_bundle_index_test},
		{"root bundle sealed source", root_bundle_import_test},
		{"root bundle import transaction", root_bundle_import_transaction_test},
		{"syscall ABI", syscall_abi_test},
		{"lifetime anchor", lifetime_anchor_test},
		{"clocksource monotonic", clocksource_test},
		{"resource account", quota_account_test},
		{"resource domain", quota_domain_test},
		{"wait operation", wait_operation_test},
		{"waitset core", waitset_core_test},
		{"private waitset", waitset_private_test},
		{"call completion", call_completion_test},
		{"deadline", deadline_test},
		{"cpu start coverage", cpu_start_coverage_test},
		{"wait token kobject", wait_token_test},
		{"memory slice", memory_slice_test},
		{"endpoint", endpoint_test},
		{"capability adapters", capability_adapter_test},
		{"private futex key", futex_test},
		{"native image wire V1", native_image_wire_v1_test},
		{"spawn transaction", spawn_test},
		{"supervisor runtime", supervisor_runtime_test},
		{"registry wire V1/core/supervisor", registry_wire_v1_and_core_test},
		{"phase4 fault gate", phase4_fault_gate_test},
		{"resource grant", resource_grant_test},
		{"resource grant irq", resource_grant_irq_test},
		{"device irq route", irq_route_test},
		{"device irq route msix", irq_route_msix_test},
		{"device irq route msix pci", irq_route_msix_pci_test},
		{"dma iova ledger", dma_iova_test},
		{"dma domain state", dma_domain_test},
		{"dma object pin", dma_object_test},
		{"dma revoke order", dma_revoke_test},
		{"dma domain revoke", dma_domain_revoke_test},
		{"dma mapping token", dma_mapping_test},
		{"xhci profile roles", xhci_profile_test},
	};

	printf("zero host unit tests (%s)\n", kmeta_get_build_triple());
	for(size_t i = 0; i < TEST_ARRAY_SIZE(suites); ++i) {
		if(!suites[i].run()) {
			fprintf(stderr, "[FAIL] %s\n", suites[i].name);
			return 1;
		}
		printf("[PASS] %s\n", suites[i].name);
	}

	printf("通过 %zu/%zu 个测试组\n", TEST_ARRAY_SIZE(suites),
		TEST_ARRAY_SIZE(suites));
	return 0;
}
