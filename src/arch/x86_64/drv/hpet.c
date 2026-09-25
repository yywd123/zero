#include <drv/hpet.h>

#include <acpi/acpi.h>

#include <mm/vmem.h>

#include <kernel/io.h>
#include <kernel/clocksource.h>
#include <kernel/log.h>
#include <kernel/paging.h>

#include <kernel/panic.h>
#include <uacpi/tables.h>
#include <uacpi/acpi.h>
#include <uacpi/utilities.h>

#define HPET_CAPABILITY 0x00
#define HPET_CONFIG 0x10
#define HPET_COUNTER 0xF0
#define HPET_CAP_COUNTER_64BIT BIT(13)

static uintptr_t hpet_base;
static uintptr_t hpet_paddr;
static uint64_t period_fs;

uint64_t hpet_read_counter(void) {
	return mmio_read64(hpet_base, HPET_COUNTER);
}

static clocksource_t hpet_cs = {
	.name = "hpet",
	.read = hpet_read_counter,
	.period_fs = 0,
};

void hpet_early_register() {
	uacpi_table tbl;
	if(uacpi_unlikely_error(uacpi_table_find_by_signature("HPET", &tbl)))
		panic("hpet: ACPI HPET table is required for the bootstrap clocksource");

	struct acpi_hpet *hpet = tbl.ptr;
	if(!hpet || hpet->hdr.length < sizeof(*hpet))
		panic("hpet: malformed ACPI HPET table");
	if(hpet->address.address_space_id != UACPI_ADDRESS_SPACE_SYSTEM_MEMORY
			|| hpet->address.address == 0)
		panic("hpet: unsupported ACPI address space=%u address=0x%lx",
			hpet->address.address_space_id, hpet->address.address);

	uint64_t physical_base = hpet->address.address;
	if(!paging_physical_range_in_direct_map_window(physical_base,
			HPET_COUNTER + sizeof(uint64_t)))
		panic("hpet: physical window 0x%lx is outside direct map", physical_base);
	hpet_paddr = (uintptr_t)physical_base;
	if(paging_direct_map_set_uc(hpet_paddr,
			HPET_COUNTER + sizeof(uint64_t), &hpet_base) != 0)
		panic("hpet: failed to map MMIO window at 0x%lx", hpet_paddr);
	uacpi_table_unref(&tbl);

	uint64_t capability = mmio_read64(hpet_base, HPET_CAPABILITY);
	if(!(capability & HPET_CAP_COUNTER_64BIT))
		panic("hpet: a 64-bit main counter is required");
	period_fs = capability >> 32;
	if(period_fs < 1000 || period_fs > 100000000)
		panic("hpet: invalid period %lu fs at physical address 0x%lx",
			period_fs, hpet_paddr);

	mmio_write64(hpet_base, HPET_CONFIG, BIT(0));

	hpet_cs.period_fs = period_fs;

	clocksource_register(&hpet_cs);
	printk("hpet: bootstrap clocksource at 0x%lx, period=%lu fs\n",
		hpet_base, period_fs);
}
