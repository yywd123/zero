#include "qemu_backend.h"

#include <kernel/io.h>

#define QEMU_DEBUG_EXIT_PORT 0xf4
#define QEMU_COM1_LINE_STATUS 0x3fd
#define QEMU_COM1_TRANSMITTER_EMPTY BIT(6)
#define QEMU_TEST_PASS 0
#define QEMU_TEST_FAIL 1
#define QEMU_TEST_PANIC 3
#define QEMU_SERIAL_DRAIN_SPINS 1000000U

static void qemu_serial_log_drain(void) {
	/* Let QEMU's chardev logfile consume the final completion marker. */
	for(uint32_t spins = QEMU_SERIAL_DRAIN_SPINS; spins != 0; spins--)
		asm volatile("pause");
}

static void qemu_serial_transmitter_drain(void) {
	for(uint32_t spins = QEMU_SERIAL_DRAIN_SPINS; spins != 0; spins--) {
		if((io_read8(QEMU_COM1_LINE_STATUS) & QEMU_COM1_TRANSMITTER_EMPTY) != 0)
			return;
		asm volatile("pause");
	}
}

[[noreturn]] static void qemu_finish(bool passed) {
	qemu_serial_transmitter_drain();
	qemu_serial_log_drain();
	io_write32(QEMU_DEBUG_EXIT_PORT, passed ? QEMU_TEST_PASS : QEMU_TEST_FAIL);
	while(1) asm volatile("hlt");
}

[[noreturn]] static void qemu_panic_exit(void) {
	qemu_serial_log_drain();
	io_write32(QEMU_DEBUG_EXIT_PORT, QEMU_TEST_PANIC);
	while(1) asm volatile("hlt");
}

const integration_test_backend_t integration_test_qemu_backend = {
	.name = "qemu-isa-debug-exit",
	.finish = qemu_finish,
	.panic_exit = qemu_panic_exit,
};
