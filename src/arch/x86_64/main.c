#include <efi/efi.h>

#include <mm/pmem.h>

#include <drv/serial.h>

#include <utils/memutils.h>

#include <kernel_meta.h>

void *efi_get_vendor_table(efi_system_table_t *system_table, guid_t vendor) {
	for(uint64_t i = 0; i < system_table->number_of_configuration_table; ++i) {
		if(memcmp(&system_table->configuration_tables[i].guid, &vendor,
							sizeof(guid_t))
			 == 0)
			return system_table->configuration_tables[i].table;
	}

	return NULL;
}

status_t kernel_main(efi_handle_t image_handle,
										 efi_system_table_t *system_table) {
	serial_init(0x3f8, 9600);

	serial_printf("TODO: 规范一下链表的行为 主要是循环这块 好乱\n");

	serial_printf("kernel loaded at %p\n", (void *)kmeta_get_imagebase());
	kmeta_show_kernel_info();

	volatile int break_flag = 1;
	while(1) {
		asm volatile("pause");
		if(*(volatile int *)&break_flag) break;
	}

	pmem_init(image_handle, system_table);
	asm("int3");

	while(1) { }

	// guid_t acpiv1_guid = EFI_ACPI_1_TABLE_GUID;
	// guid_t acpiv2_guid = EFI_ACPI_2_TABLE_GUID;

	// acpi_init(efi_get_vendor_table(system_table, acpiv1_guid),
	// 					efi_get_vendor_table(system_table, acpiv2_guid));

	// hpet_init();

	// lapic_init();

	// processor_self_init();
	// intr_init();
	// intr_load_idt();

	// smp_init();

	// task_add_test_tasks();

	// lapic_start_timer();

	// for(int i = 0; i < 10; ++i) {
	// 	hpet_sleep(1000000000);

	// 	serial_printf("sched_get_tick: %u\n", sched_get_tick());
	// }

	// __asm__ volatile("cli");

	// __early_panic(0x11223344, 0x55667788);

	while(1);
}