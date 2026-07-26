#include <stdio.h>

#include <kernel_meta.h>

#include "test.h"

bool memutils_test(void);
bool buddy_test(void);
bool atomic_test(void);
bool capability_handle_test(void);
bool capability_batch_test(void);
bool sort_test(void);
bool acpi_test(void);
bool boot_cmdline_test(void);
bool igfx_test(void);
bool pci_test(void);
bool pmem_test(void);
bool log_format_test(void);
bool syscall_abi_test(void);
bool clocksource_test(void);
bool resource_account_test(void);
bool resource_domain_test(void);
bool wait_test(void);
bool deadline_test(void);
bool wait_token_test(void);
bool memory_slice_test(void);
bool endpoint_test(void);
bool capability_adapter_test(void);
bool futex_test(void);
bool registry_v1_test(void);
bool phase4_fault_gate_test(void);
bool native_image_v1_test(void);
bool spawn_v1_test(void);
bool supervisor_runtime_v1_test(void);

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
		{"buddy", buddy_test},
		{"atomic", atomic_test},
		{"capability handle", capability_handle_test},
		{"capability batch escrow", capability_batch_test},
		{"sort", sort_test},
		{"ACPI bounds", acpi_test},
		{"boot command line", boot_cmdline_test},
		{"driver: IGFX", igfx_test},
		{"driver: PCI", pci_test},
		{"physical memory map", pmem_test},
		{"log formatting", log_format_test},
		{"syscall ABI", syscall_abi_test},
		{"clocksource monotonic", clocksource_test},
		{"resource account", resource_account_test},
		{"resource domain", resource_domain_test},
		{"formal wait", wait_test},
		{"deadline", deadline_test},
		{"wait token kobject", wait_token_test},
		{"memory slice", memory_slice_test},
		{"endpoint", endpoint_test},
		{"capability adapters", capability_adapter_test},
		{"private futex key", futex_test},
		{"native image V1", native_image_v1_test},
		{"spawn transaction V1", spawn_v1_test},
		{"supervisor runtime V1", supervisor_runtime_v1_test},
		{"registry/spawn supervisor V1", registry_v1_test},
		{"phase4 fault gate", phase4_fault_gate_test},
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
