#pragma once

#include <kernel/apic.h>
#include <kernel/root_terminal.h>

typedef enum x86_terminal_dump_kind {
#ifdef QEMU_INTEGRATION_TEST
	X86_TERMINAL_DUMP_COMPLETION_TEST_PASS,
	X86_TERMINAL_DUMP_COMPLETION_TEST_FAIL,
#endif

	X86_TERMINAL_DUMP_ROOT_MAIN_EXIT,
	X86_TERMINAL_DUMP_FATAL_PANIC,
	X86_TERMINAL_DUMP_FATAL_KERNEL_EXCEPTION,
	X86_TERMINAL_DUMP_FATAL_IST,
	X86_TERMINAL_DUMP_DIAGNOSTIC_NMI_SNAPSHOT,
} x86_terminal_dump_kind_t;

void x86_terminal_dump_begin(x86_terminal_dump_kind_t kind);
void x86_terminal_dump_section(const char *schema, const char *data,
	size_t length);
void x86_terminal_dump_stack(uintptr_t frame_pointer, uintptr_t stack_pointer,
	bool cpu_state_available);
void x86_terminal_dump_stop(const apic_fatal_stop_result_t *result);
const char *x86_terminal_stop_status(bool coverage_known,
		const apic_fatal_stop_result_t *stop);
void x86_terminal_dump_capture(void);
void x86_terminal_dump_ring(void);
void x86_terminal_dump_end(void);
typedef enum x86_terminal_serial_event {
	X86_TERMINAL_SERIAL_EVENT_REDUMP,
	X86_TERMINAL_SERIAL_EVENT_REBOOT,
} x86_terminal_serial_event_t;
x86_terminal_serial_event_t x86_terminal_serial_wait_event(void);
[[noreturn]] void x86_terminal_wait_reboot(void);
[[noreturn]] void x86_terminal_root_main_exit(const root_terminal_facts_t *facts);
