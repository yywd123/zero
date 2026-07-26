#include <efi/efi.h>

#include <kernel/apic.h>
#include <kernel/ioapic.h>
#include <kernel/cpu.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif
#include <kernel/sched.h>
#include <kernel/syscall.h>
#ifndef QEMU_INTEGRATION_TEST
#include <kernel/production_init.h>
#endif

#include <mm/kmalloc.h>

#include <drv/pci.h>
#include <drv/platform.h>
#include <drv/hpet.h>

#include <utils/memutils.h>
#include <utils/debug.h>

#include <kernel_meta.h>

#include <acpi/acpi.h>
#include <uacpi/sleep.h>

#define IDLE_REAPER_BUDGET 16

static guarded_stack_mapping_t bsp_bootstrap_stack;

[[noreturn]] extern void arch_switch_stack_and_call(
	void (*entry)(char *), char *argument, uintptr_t stack_top);

[[noreturn]] static void kernel_main_guarded(char *load_options);

void *efi_get_vendor_table(guid_t *vendor) {
	efi_system_table_t *st = g_efi_system_table;
	if(!st || !vendor || !st->conf_tables) return NULL;
	if(st->conf_table_nentries
			> SIZE_MAX / sizeof(efi_configuration_table_t))
		return NULL;

	void *table = NULL;
	uint64_t n = st->conf_table_nentries;
	for(uint64_t i = 0; i < n; ++i) {
		if(memcmp(&st->conf_tables[i].guid, vendor, sizeof(guid_t))) continue;

		table = st->conf_tables[i].table;
		break;
	}

	return table ? vmem_higher_half_ptr(table) : NULL;
}

void show_mem_usage(const char *msg) {
	uint64_t total = buddy_total_pages();
	uint64_t allocated = buddy_allocated_pages();
	printk("%s\n", msg);
	printk("memory usage: %ldpages/%ldpages(%.1f%% used)\n",
				 allocated,
				 total,
				 total ? 100. * allocated / total : 0.);
}

int system_shutdown(void) {
	printk("shutting down...\n");

	irq_flags_t irq_flags;
	asm volatile("pushfq; popq %0; cli" : "=r"(irq_flags) : : "memory");

	uacpi_status ret = uacpi_prepare_for_sleep_state(UACPI_SLEEP_STATE_S5);
	if(uacpi_unlikely_error(ret)) goto restore_interrupts;

	ret = uacpi_enter_sleep_state(UACPI_SLEEP_STATE_S5);
	if(uacpi_unlikely_error(ret)) goto restore_interrupts;

	asm volatile("pushq %0; popfq" : : "r"(irq_flags) : "memory");
	return 0;

restore_interrupts:
	asm volatile("pushq %0; popfq" : : "r"(irq_flags) : "memory");
	return -EIO;
}

[[noreturn]] void kernel_main(char *load_options) {
	paging_cache_type_init();
	g_load_option = load_options ? load_options : "";

	printk("zero version '%s' (%s)\n", kmeta_get_version_id(), BUILD_TRIPLE);
	printk("kernel load option: [%s]\n", g_load_option);

	buddy_init();
	pmem_init();
	paging_direct_map_finalize_nx();
	slub_init();
	kmalloc_init();
	if(paging_thread_kernel_stack_alloc(&bsp_bootstrap_stack) != 0)
		panic("kernel: failed to allocate guarded BSP stack");
	arch_switch_stack_and_call(kernel_main_guarded, load_options,
		bsp_bootstrap_stack.usable_top);
}

[[noreturn]] static void kernel_main_guarded(char *load_options) {
	(void)load_options;

	acpi_init();
	hpet_early_register();

	apic_init();
	ioapic_init();

	cpu_init_self();
	per_cpu->flags |= CPU_BSP;
	intr_init();
	intr_load_idt();
	paging_init_smp();

	pci_bus_init();
	platform_bus_init();

	uacpi_status acpi_status = acpi_load_namespace();
	if(uacpi_unlikely_error(acpi_status))
		panic("kernel: ACPI namespace setup failed: %s",
			uacpi_status_to_string(acpi_status));

	show_mem_usage("post acpi_load_namespace");

	acpi_discover_devices();

	driver_init_all();

	printk("kernel base 0x%016lx\n", kmeta_get_image_base());

	sched_init();
	syscall_init();
	sched_init_cpu();
	/* Fatal-stop availability is not an all-AP-ready publication. */
	apic_mark_nmi_stop_available();
	apic_start_timer();
	cpu_wakeup_all_ap();

#ifdef QEMU_INTEGRATION_TEST
	integration_test_run();
#else
	production_init_bootstrap();
#endif

	while(1) {
		sched_reap(IDLE_REAPER_BUDGET);
		asm volatile("hlt");
	}
}
