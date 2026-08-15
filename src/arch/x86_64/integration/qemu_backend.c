#include "qemu_backend.h"

#include <drv/early_serial.h>
#include <kernel/apic.h>
#include <kernel/fatal_dump.h>
#include <kernel/io.h>
#include <integration/manifest.h>

#define QEMU_DEBUG_EXIT_PORT 0xf4
#define QEMU_TEST_PASS 0
#define QEMU_TEST_FAIL 1
#define QEMU_TEST_PANIC 3
#define QEMU_TEST_UART_POLL_EXHAUSTED 4

[[noreturn, gnu::noinline]] void terminal_hang_loop(void) {
	asm volatile("cli");
	while(1) asm volatile("hlt");
}

static void terminal_fault_or_exit(bool fault) {
	const integration_test_runtime_config_t *config =
		integration_test_runtime_config();
	if(fault && config
			&& config->terminal_policy == INTEGRATION_TEST_TERMINAL_HANG_ON_FAULT) {
		static const char message[] =
			"terminal: fault hanging for gdb (qemu -s :1234)\n";
		early_serial_emergency_write(message, sizeof(message) - 1);
		terminal_hang_loop();
	}
}

[[noreturn]] static void qemu_finish(bool passed) {
	asm volatile("cli");
	apic_fatal_stop_result_t stop = apic_fatal_stop_others();
	if(!stop.owner) while(1) asm volatile("hlt");
	early_serial_terminal_seize();
	x86_fatal_dump_begin(passed ? "test-pass" : "test-fail");
	static const char pass_record[] = "test_result=pass\n";
	static const char fail_record[] = "test_result=fail\n";
	const char *record = passed ? pass_record : fail_record;
	size_t record_size = passed ? sizeof(pass_record) - 1 : sizeof(fail_record) - 1;
	x86_fatal_dump_section("zero.dump.test.v1", record, record_size);
	x86_fatal_dump_stop(&stop);
	x86_fatal_dump_capture();
	x86_fatal_dump_ring();
	x86_fatal_dump_end();
	terminal_fault_or_exit(!passed);
	io_write32(QEMU_DEBUG_EXIT_PORT, passed ? QEMU_TEST_PASS : QEMU_TEST_FAIL);
	while(1) asm volatile("hlt");
}

[[noreturn]] static void qemu_panic_exit(uintptr_t transport_status) {
	terminal_fault_or_exit(true);
	io_write32(QEMU_DEBUG_EXIT_PORT,
		transport_status == EARLY_SERIAL_EMERGENCY_POLL_BUDGET_EXHAUSTED
			? QEMU_TEST_UART_POLL_EXHAUSTED : QEMU_TEST_PANIC);
	while(1) asm volatile("hlt");
}

const integration_test_backend_t integration_test_qemu_backend = {
	.name = "qemu-isa-debug-exit",
	.finish = qemu_finish,
	.panic_exit = qemu_panic_exit,
};
