#include <efi/efi.h>

#include <kernel/machine_conf.h>
#include <kernel/paging.h>
#include <kernel/apic.h>
#include <kernel/cpu.h>
#include <kernel/intr.h>

#include <mm/pmem.h>
#include <mm/vmem.h>
#include <mm/buddy.h>
#include <mm/slub.h>

#include <drv/serial.h>

#include <utils/memutils.h>

#include <kernel_meta.h>

#include <acpi/acpi.h>
#include <acpi/hpet.h>

void *efi_get_vendor_table(guid_t *vendor) {
	efi_system_table_t *system_table = efi_acquire_system_table();

	void *table = NULL;
	int ntables = system_table->number_of_configuration_table;
	for(int i = 0; i < ntables; ++i) {
		if(memcmp(&system_table->configuration_tables[i].guid, vendor,
							sizeof(guid_t)))
			continue;

		table = system_table->configuration_tables[i].table;
		break;
	}

	efi_release_system_table(system_table);
	return table;
}

status_t kernel_main() {
	debug_msg("kernel loaded at %p", (void *)kmeta_get_image_base());
	kmeta_show_kernel_info();

	volatile int break_flag = 1;
	while(1) {
		asm volatile("pause");
		if(*(volatile int *)&break_flag) break;
	}

	buddy_preinit();
	pmem_init();

	debug_msg("kernel cmdline: [%s]",
						(char *)vmem_higher_half(EFI_ASCII_LOAD_OPTION_ADDR));

	// asm("int3");

	guid_t acpiv1_guid = EFI_ACPI_1_TABLE_GUID;
	guid_t acpiv2_guid = EFI_ACPI_2_TABLE_GUID;

	acpi_init(efi_get_vendor_table(&acpiv1_guid),
						efi_get_vendor_table(&acpiv2_guid));

	hpet_init();

	apic_init();

	cpu_init_self();
	per_cpu->flags |= CPU_BSP;
	intr_init();
	intr_load_idt();

	cpu_wakeup_all_ap();
	paging_kpgd_clean_and_fit();	//	此行后内核地址访问都应为高端地址

	while(1) {
		serial_printf("我是%u号核心!\n", per_cpu->apic_id);
		hpet_sleep(1000000000);
	}

	while(1);
}