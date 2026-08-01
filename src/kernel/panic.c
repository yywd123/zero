#include <kernel/panic.h>

#include <drv/early_serial.h>
#include <kernel/apic.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif

#include <third-party/nanoprintf.h>

[[noreturn]] void panic_impl(const char *fmt, ...) {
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
	uintptr_t caller = (uintptr_t)__builtin_return_address(0);
	uintptr_t image_base = kmeta_get_image_base();
	if(length < sizeof(record) - 1) {
		int suffix = npf_snprintf(record + length, sizeof(record) - length,
			" caller=[<%lx>] +0x%lx", caller, caller - image_base);
		if(suffix > 0) length += (size_t)suffix;
	}
	if(length >= sizeof(record) - 1) length = sizeof(record) - 2;
	record[length++] = '\n';
	early_serial_emergency_write(record, length);
	apic_emergency_stop_others();

	asm volatile("cli");
#ifdef QEMU_INTEGRATION_TEST
	integration_test_panic_exit();
#endif
	while(1) asm volatile("hlt");
}
