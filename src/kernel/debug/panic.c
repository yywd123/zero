#include <kernel/panic.h>

#include <drv/emergency_serial.h>
#include <kernel/apic.h>
#include <kernel/cpu.h>
#include <kernel/fatal_capture.h>
#include <kernel/terminal_dump.h>
#include <kernel/integration_test.h>
#include <kernel/sched.h>

#include <third-party/nanoprintf.h>

[[noreturn]] static void panic_halt(void) {
	while(1) asm volatile("hlt");
}

[[noreturn]] void panic_impl(const char *fmt, ...) {
	asm volatile("cli");
	uintptr_t caller = (uintptr_t)__builtin_return_address(0);
	uintptr_t frame_pointer = (uintptr_t)__builtin_frame_address(0);
	uintptr_t stack_pointer;
	asm volatile("mov %%rsp, %0" : "=r"(stack_pointer));
	uint64_t cr3;
	asm volatile("mov %%cr3, %0" : "=r"(cr3));
	cpu_t *cpu = cpu_diagnostic_self();
	x86_crash_capture_panic(cpu, caller, stack_pointer, frame_pointer, cr3);
	apic_fatal_stop_result_t stop = apic_fatal_stop_others();
	if(!stop.owner) panic_halt();
	INTEGRATION_HOOK_FATAL_OWNER_READY();
	emergency_serial_terminal_seize();

	char record[1024];
	int prefix = npf_snprintf(record, sizeof(record), "panic: ");
	if(prefix < 0) prefix = 0;

	va_list args;
	va_start(args, fmt);
	int body = npf_vsnprintf(record + prefix, sizeof(record) - prefix,
		fmt, args);
	va_end(args);
	if(body < 0) body = 0;
	size_t length = prefix + (size_t)body;
	if(length >= sizeof(record)) length = sizeof(record) - 1;
	uintptr_t image_base = kmeta_get_image_base();
	thread_t *thread = cpu ? cpu->current_thread : NULL;
	uint64_t cpu_id = cpu ? cpu->apic_id : UINT64_MAX;
	uint64_t thread_id = thread ? thread->object.debug_id : 0;
	uint64_t process_id = thread && thread->process
		? thread->process->object.debug_id : 0;
	if(length < sizeof(record) - 1) {
		record[length++] = '\n';
		int suffix = npf_snprintf(record + length, sizeof(record) - length,
			"caller=[<%lx>] +0x%lx cpu=%lx thread=%lx process=%lx rsp=%lx rbp=%lx cr3=%lx",
			caller, caller - image_base, cpu_id, thread_id, process_id,
			stack_pointer, frame_pointer, cr3);
		if(suffix > 0) length += (size_t)suffix;
	}
	if(length >= sizeof(record) - 1) length = sizeof(record) - 2;
	record[length++] = '\n';
	x86_terminal_dump_begin(X86_TERMINAL_DUMP_FATAL_PANIC);
	x86_terminal_dump_section("zero.dump.panic.v1", record, length);
	x86_terminal_dump_stop(&stop);
	x86_terminal_dump_capture();
	/* The panic CPU's own stack is readable even when remote stop is incomplete. */
	x86_terminal_dump_stack(frame_pointer, stack_pointer, cpu != NULL);
	x86_terminal_dump_ring();
	x86_terminal_dump_end();
	/* panic 后的终态由 terminal owner 接管并保持可观测。 */
	INTEGRATION_HOOK_PANIC_EXIT(emergency_serial_status());
	x86_terminal_wait_reboot();
}
