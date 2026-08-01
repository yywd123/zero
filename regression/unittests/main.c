#include <stdio.h>

#include <kernel/meta.h>

#include "../../unittests/test.h"

bool device_v1_abi_test(void);
bool device_v1_test(void);
bool synthetic_device_test(void);
bool synthetic_uart_v1_test(void);

typedef bool (*test_function_t)(void);

typedef struct {
	const char *name;
	test_function_t run;
} test_suite_t;

int main(void) {
	const test_suite_t suites[] = {
		{"private Device V1 regression ABI", device_v1_abi_test},
		{"device snapshot/claim V1", device_v1_test},
		{"synthetic device resource V1", synthetic_device_test},
		{"synthetic UART V1 sequencing", synthetic_uart_v1_test},
	};

	printf("zero Device V1 host regression tests (%s)\n",
		kmeta_get_build_triple());
	for(size_t i = 0; i < TEST_ARRAY_SIZE(suites); ++i) {
		if(!suites[i].run()) {
			fprintf(stderr, "[FAIL] %s\n", suites[i].name);
			return 1;
		}
		printf("[PASS] %s\n", suites[i].name);
	}

	printf("passed %zu/%zu Device V1 regression groups\n",
		TEST_ARRAY_SIZE(suites), TEST_ARRAY_SIZE(suites));
	return 0;
}
