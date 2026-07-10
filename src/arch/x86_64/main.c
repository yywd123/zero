#include <efi/efi.h>

#include <kernel/machine_conf.h>
#include <kernel/paging.h>
#include <kernel/apic.h>
#include <kernel/ioapic.h>
#include <kernel/cpu.h>
#include <kernel/intr.h>
#include <kernel/log.h>
#include <kernel/console.h>
#include <kernel/clocksource.h>

#include <mm/pmem.h>
#include <mm/vmem.h>
#include <mm/buddy.h>
#include <mm/slub.h>
#include <mm/kmalloc.h>

#include <drv/pci.h>
#include <drv/platform.h>

#include <drv/driver.h>
#include <arch/x86_64/drv/early_serial.h>

#include <utils/math_helper.h>
#include <utils/memutils.h>
#include <utils/debug.h>

#include <kernel_meta.h>

#include <acpi/acpi.h>
#include <arch/x86_64/drv/hpet.h>
#include <uacpi/sleep.h>

void *efi_get_vendor_table(guid_t *vendor) {
	efi_system_table_t *st = g_efi_system_table;

	void *table = NULL;
	int n = st->conf_table_nentries;
	for(int i = 0; i < n; ++i) {
		if(memcmp(&st->conf_tables[i].guid, vendor, sizeof(guid_t)))
			continue;

		table = st->conf_tables[i].table;
		break;
	}

	return vmem_higher_half_ptr(table);
}

void show_mem_usage(const char *msg) {
	uint64_t total = buddy_total_pages();
	uint64_t allocated = buddy_allocated_pages();
	printk("%s\n", msg);
	printk("memory usage: %ldpages/%ldpages(%.1f%% used)\n", allocated, total, 100. * allocated / total);
}

int system_shutdown(void) {
	printk("shutting down...\n");
	
	asm("cli");
	
	uacpi_status ret = uacpi_prepare_for_sleep_state(UACPI_SLEEP_STATE_S5);
	if (uacpi_unlikely_error(ret)) {
		return -1;
	}

	ret = uacpi_enter_sleep_state(UACPI_SLEEP_STATE_S5);
	if (uacpi_unlikely_error(ret)) {
		return -1;
	}

	return 0;
}

status_t kernel_main(char* load_options) {
	g_load_option = load_options;

	printk("zero version '%s' (%s)\n", kmeta_get_version_id(), BUILD_TRIPLE);
	printk("kernel load option: [%s]\n", g_load_option);

	buddy_init();
	pmem_init();
	slub_init();
	kmalloc_init();

	acpi_init();

	hpet_early_register();

	apic_init();
	ioapic_init();

	cpu_init_self();
	per_cpu->flags |= CPU_BSP;
	intr_init();
	intr_load_idt();

	pci_init();

	platform_bus_init();

	acpi_load_namespace();

	show_mem_usage("post acpi_load_namespace");
	acpi_discover_devices();

	driver_init_all();
	acpi_dump_device_tree();

	system_shutdown();

	while(1);
}
