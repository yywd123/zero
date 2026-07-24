#include <stdio.h>

#include <kernel_meta.h>

#include "test.h"

bool memutils_test(void);
bool buddy_test(void);
bool atomic_test(void);
bool capability_handle_test(void);
bool sort_test(void);
bool acpi_test(void);
bool boot_cmdline_test(void);
bool igfx_test(void);
bool pci_test(void);
bool pmem_test(void);
bool log_format_test(void);
bool syscall_abi_test(void);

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
		{"sort", sort_test},
		{"ACPI bounds", acpi_test},
		{"boot command line", boot_cmdline_test},
		{"driver: IGFX", igfx_test},
		{"driver: PCI", pci_test},
		{"physical memory map", pmem_test},
		{"log formatting", log_format_test},
		{"syscall ABI", syscall_abi_test},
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
