#include <kernel/panic.h>

#include <drv/early_serial.h>
#include <kernel/apic.h>
#include <kernel/fatal_dump.h>
#include <kernel/integration_test.h>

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
	apic_fatal_stop_result_t stop = apic_fatal_stop_others();
	if(!stop.owner) panic_halt();
	early_serial_terminal_seize();

	char record[640];
	int prefix = npf_snprintf(record, sizeof(record), "panic: ");
	if(prefix < 0) prefix = 0;
	if((size_t)prefix >= sizeof(record)) prefix = sizeof(record) - 1;

	va_list args;
	va_start(args, fmt);
	int body = npf_vsnprintf(record + prefix, sizeof(record) - prefix,
		fmt, args);
	va_end(args);
	if(body < 0) body = 0;
	size_t length = prefix + (size_t)body;
	if(length >= sizeof(record)) length = sizeof(record) - 1;
	uintptr_t image_base = kmeta_get_image_base();
	if(length < sizeof(record) - 1) {
		int suffix = npf_snprintf(record + length, sizeof(record) - length,
			" caller=[<%lx>] +0x%lx", caller, caller - image_base);
		if(suffix > 0) length += (size_t)suffix;
	}
	if(length >= sizeof(record) - 1) length = sizeof(record) - 2;
	record[length++] = '\n';
	x86_fatal_dump_begin("panic");
	x86_fatal_dump_section("zero.fatal.panic.v1", record, length);
	x86_fatal_dump_stack(frame_pointer, stack_pointer, stop.stop_available);
	x86_fatal_dump_stop(&stop);
	x86_fatal_dump_ring();
	x86_fatal_dump_end();

	INTEGRATION_HOOK_PANIC_EXIT();
	panic_halt();
}
