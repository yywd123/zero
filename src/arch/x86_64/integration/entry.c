#include <kernel/integration_test.h>

#ifdef QEMU_INTEGRATION_TEST

[[noreturn]] void integration_test_common_arch_run(void);

[[noreturn]] void integration_test_run(void) {
	integration_test_common_arch_run();
}

#endif
