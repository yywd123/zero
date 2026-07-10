#include <drv/driver.h>
#include <drv/hpet.h>

#include <mm/vmem.h>

#include <kernel/io.h>
#include <kernel/device.h>
#include <kernel/clocksource.h>
#include <kernel/log.h>

#include <utils/debug.h>
#include <utils/string.h>

#include <uacpi/tables.h>
#include <uacpi/acpi.h>
#include <uacpi/utilities.h>

#define HPET_CAPABILITY 0x00
#define HPET_CONFIG 0x10
#define HPET_COUNTER 0xF0

static uintptr_t hpet_base;
static uint64_t period_fs;

uint64_t hpet_read_counter(void) {
	return mmio_read64(hpet_base, HPET_COUNTER);
}

uint64_t hpet_get_timestamp(void) {
	return (hpet_read_counter() * period_fs) / 1000;
}

bool hpet_is_available(void) {
	return hpet_base != 0;
}

void hpet_sleep(uint64_t ns) {
	if (hpet_base == 0) {
		volatile uint64_t loops = ns / 4;
		while (loops--) { asm volatile("pause"); }
		return;
	}
	uint64_t target = hpet_get_timestamp() + ns;
	while (hpet_get_timestamp() < target);
}

static int hpet_probe(device_t *dev) {
	if (!dev->acpi_node)
		return 0;

	uacpi_namespace_node_info *info = NULL;
	if (uacpi_unlikely_error(uacpi_get_namespace_node_info(dev->acpi_node, &info)))
		return 0;

	int matched = 0;
	if ((info->flags & UACPI_NS_NODE_INFO_HAS_HID) && info->hid.value) {
		if (strcmp(info->hid.value, "PNP0103") == 0)
			matched = 1;
	}
	uacpi_free_namespace_node_info(info);
	if (!matched)
		return 0;

	if (dev->nr_resources < 1 || !dev->resources)
		return 0;

	uintptr_t addr = vmem_higher_half(dev->resources[0].start);

	uint64_t new_period_fs = mmio_read64(hpet_base, HPET_CAPABILITY) >> 32;
	// mmio_write64(hpet_base, HPET_CONFIG, BIT(0));

	printk("hpet: probed at 0x%lx, period=%lu fs\n", addr, new_period_fs);
	return 1;
}

BUILTIN_DRIVER(hpet, {
	.name = "hpet",
	.bus_name = "platform",
	.id_table = NULL,
	.probe = hpet_probe
});

static clocksource_t early_hpet_cs = {
	.name = "early_hpet",
	.read = hpet_read_counter,
	.period_fs = 0,
};

void hpet_early_register(void) {
	uacpi_table tbl;
	if (uacpi_unlikely_error(uacpi_table_find_by_signature("HPET", &tbl))) {
		hpet_base = 0;
		return;
	}

	struct acpi_hpet *table = tbl.ptr;
	hpet_base = vmem_higher_half(table->address.address);

	period_fs = mmio_read64(hpet_base, HPET_CAPABILITY) >> 32;

	mmio_write64(hpet_base, HPET_CONFIG, BIT(0));

	early_hpet_cs.period_fs = period_fs;
	clocksource_register(&early_hpet_cs);
}

void hpet_early_unregister(void) {
	clocksource_unregister();
}

void hpet_early_reset(void) {
	if (hpet_base == 0)
		return;
	mmio_write64(hpet_base, HPET_CONFIG, 0);
}
