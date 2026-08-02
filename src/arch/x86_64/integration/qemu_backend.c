#include "qemu_backend.h"

#include <kernel/io.h>

#define QEMU_DEBUG_EXIT_PORT 0xf4
#define QEMU_TEST_PASS 0
#define QEMU_TEST_FAIL 1
#define QEMU_TEST_PANIC 3
#define QEMU_PANIC_SERIAL_DRAIN_SPINS 1000000U

[[noreturn]] static void qemu_finish(bool passed) {
	io_write32(QEMU_DEBUG_EXIT_PORT, passed ? QEMU_TEST_PASS : QEMU_TEST_FAIL);
	while(1) asm volatile("hlt");
}

[[noreturn]] static void qemu_panic_exit(void) {
	/* Let QEMU's chardev logfile consume the final emergency marker. */
	for(uint32_t spins = QEMU_PANIC_SERIAL_DRAIN_SPINS; spins != 0; spins--)
		asm volatile("pause");
	io_write32(QEMU_DEBUG_EXIT_PORT, QEMU_TEST_PANIC);
	while(1) asm volatile("hlt");
}

const integration_test_backend_t integration_test_qemu_backend = {
	.name = "qemu-isa-debug-exit",
	.finish = qemu_finish,
	.panic_exit = qemu_panic_exit,
};
