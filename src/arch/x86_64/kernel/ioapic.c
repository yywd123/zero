#include <kernel/ioapic.h>
#include <kernel/apic.h>
#include <kernel/io.h>

#include <mm/vmem.h>

#include <utils/debug.h>

#include <uacpi/tables.h>
#include <uacpi/acpi.h>

static uintptr_t ioapic_base = 0;

static uint32_t ioapic_read(uint8_t reg) {
	mmio_write32(ioapic_base, IOAPIC_REG_INDEX, reg);
	return mmio_read32(ioapic_base, IOAPIC_REG_DATA);
}

static void ioapic_write(uint8_t reg, uint32_t val) {
	mmio_write32(ioapic_base, IOAPIC_REG_INDEX, reg);
	mmio_write32(ioapic_base, IOAPIC_REG_DATA, val);
}

static void ioapic_do_ack(struct irq_controller *ctrl,
													uintptr_t ctrl_data,
													uint8_t vector) {
	(void)ctrl;
	(void)ctrl_data;
	(void)vector;
}

static void ioapic_do_mask(struct irq_controller *ctrl,
													 uintptr_t ctrl_data,
													 uint8_t vector) {
	(void)ctrl;
	(void)vector;
	uint8_t gsi = (uint8_t)ctrl_data;
	uint32_t entry_low = ioapic_read(IOAPIC_REDIR_TBL + gsi * 2);
	ioapic_write(IOAPIC_REDIR_TBL + gsi * 2, entry_low | IOAPIC_REDIR_MASKED);
}

static void ioapic_do_unmask(struct irq_controller *ctrl,
														 uintptr_t ctrl_data,
														 uint8_t vector) {
	(void)ctrl;
	(void)vector;
	uint8_t gsi = (uint8_t)ctrl_data;
	uint32_t entry_low = ioapic_read(IOAPIC_REDIR_TBL + gsi * 2);
	ioapic_write(IOAPIC_REDIR_TBL + gsi * 2, entry_low & ~IOAPIC_REDIR_MASKED);
}

static void ioapic_do_install(struct irq_controller *ctrl,
															uintptr_t ctrl_data,
															uint8_t vector) {
	(void)ctrl;
	uint8_t gsi = (uint8_t)ctrl_data;

	ioapic_write(IOAPIC_REDIR_TBL + gsi * 2, vector | IOAPIC_REDIR_MASKED);
	ioapic_write(IOAPIC_REDIR_TBL + gsi * 2 + 1, 0);

	(void)gsi;
	(void)vector;
}

static void ioapic_do_uninstall(struct irq_controller *ctrl,
																uintptr_t ctrl_data,
																uint8_t vector) {
	ioapic_do_mask(ctrl, ctrl_data, vector);
}

struct irq_controller g_ioapic_controller = {
		.ack = ioapic_do_ack,
		.mask = ioapic_do_mask,
		.unmask = ioapic_do_unmask,
		.install = ioapic_do_install,
		.uninstall = ioapic_do_uninstall,
};

void ioapic_init() {
	uacpi_table tbl;
	if(uacpi_unlikely_error(uacpi_table_find_by_signature("APIC", &tbl)))
		panic("ioapic: can't get MADT table from acpi");

	struct acpi_madt *madt = tbl.ptr;
	int length = madt->hdr.length - sizeof(struct acpi_madt);
	for(struct acpi_entry_hdr *mentry = madt->entries; length > 0;
			length -= mentry->length) {
		if(mentry->type == ACPI_MADT_ENTRY_TYPE_IOAPIC) {
			struct acpi_madt_ioapic *ioapic =
				(struct acpi_madt_ioapic *)mentry;
			ioapic_base = vmem_higher_half(ioapic->address);
			break;
		}

		mentry = (struct acpi_entry_hdr *)((uintptr_t)mentry + mentry->length);
	}

	if(!ioapic_base) {
		printk("ioapic: no IOAPIC found\n");
	}

	uint32_t ver = ioapic_read(IOAPIC_VER);
	uint32_t max_entries = (ver >> 16) & 0xff;
	for(size_t i = 0; i <= max_entries; i++) {
		ioapic_write(IOAPIC_REDIR_TBL + i * 2, IOAPIC_REDIR_MASKED);
		ioapic_write(IOAPIC_REDIR_TBL + i * 2 + 1, 0);
	}

	debug_msg("ioapic: version %x, %d entries, base 0x%lx", ver, max_entries + 1,
						ioapic_base);
}
