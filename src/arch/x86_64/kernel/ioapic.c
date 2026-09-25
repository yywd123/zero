#include <kernel/ioapic.h>
#include <kernel/apic.h>
#include <kernel/io.h>
#include <kernel/paging.h>

#include <acpi/acpi.h>

#include <mm/vmem.h>

#include <kernel/panic.h>
#include <utils/memutils.h>

#include <uacpi/tables.h>
#include <uacpi/acpi.h>

#define IOAPIC_CTRL_GSI_MASK UINT32_MAX
#define IOAPIC_CTRL_ACTIVE_LOW BIT(32)
#define IOAPIC_CTRL_LEVEL BIT(33)

struct ioapic_instance {
	uintptr_t base;
	uint32_t gsi_base;
	uint32_t redir_count;
	uint8_t id;
};

static struct ioapic_instance ioapics[ACPI_MAX_IOAPICS];
static size_t ioapic_count;
static struct acpi_interrupt_topology interrupt_topology;
static uint8_t ioapic_destination;
static irq_spinlock_t ioapic_lock = {0};

static struct ioapic_instance *ioapic_for_gsi(uint32_t gsi) {
	for(size_t i = 0; i < ioapic_count; i++) {
		struct ioapic_instance *ioapic = &ioapics[i];
		if(gsi >= ioapic->gsi_base
				&& gsi - ioapic->gsi_base < ioapic->redir_count)
			return ioapic;
	}
	return NULL;
}

bool ioapic_gsi_valid(uint32_t gsi) {
	return ioapic_for_gsi(gsi) != NULL;
}

static uint32_t ioapic_ctrl_gsi(uintptr_t ctrl_data) {
	return (uint32_t)(ctrl_data & IOAPIC_CTRL_GSI_MASK);
}

static struct ioapic_instance *ioapic_resolve(uintptr_t ctrl_data,
		uint32_t *index) {
	uint32_t gsi = ioapic_ctrl_gsi(ctrl_data);
	struct ioapic_instance *ioapic = ioapic_for_gsi(gsi);
	if(!ioapic)
		panic("ioapic: GSI %u is not routed by MADT", gsi);
	*index = gsi - ioapic->gsi_base;
	return ioapic;
}

static uint32_t ioapic_read_unlocked(struct ioapic_instance *ioapic,
		uint8_t reg) {
	mmio_write32(ioapic->base, IOAPIC_REG_INDEX, reg);
	return mmio_read32(ioapic->base, IOAPIC_REG_DATA);
}

static void ioapic_write_unlocked(struct ioapic_instance *ioapic,
		uint8_t reg, uint32_t val) {
	mmio_write32(ioapic->base, IOAPIC_REG_INDEX, reg);
	mmio_write32(ioapic->base, IOAPIC_REG_DATA, val);
}

static void ioapic_do_ack(struct irq_controller *ctrl,
		uintptr_t ctrl_data, uint8_t vector) {
	(void)ctrl;
	(void)ctrl_data;
	(void)vector;
}

static void ioapic_do_mask(struct irq_controller *ctrl,
		uintptr_t ctrl_data, uint8_t vector) {
	(void)ctrl;
	(void)vector;
	uint32_t index;
	struct ioapic_instance *ioapic = ioapic_resolve(ctrl_data, &index);
	irq_flags_t flags = irq_spinlock_acquire(&ioapic_lock);
	uint32_t low = ioapic_read_unlocked(ioapic,
		IOAPIC_REDIR_TBL + index * 2);
	ioapic_write_unlocked(ioapic, IOAPIC_REDIR_TBL + index * 2,
		low | IOAPIC_REDIR_MASKED);
	irq_spinlock_release(&ioapic_lock, flags);
}

static void ioapic_do_unmask(struct irq_controller *ctrl,
		uintptr_t ctrl_data, uint8_t vector) {
	(void)ctrl;
	(void)vector;
	uint32_t index;
	struct ioapic_instance *ioapic = ioapic_resolve(ctrl_data, &index);
	irq_flags_t flags = irq_spinlock_acquire(&ioapic_lock);
	uint32_t low = ioapic_read_unlocked(ioapic,
		IOAPIC_REDIR_TBL + index * 2);
	ioapic_write_unlocked(ioapic, IOAPIC_REDIR_TBL + index * 2,
		low & ~IOAPIC_REDIR_MASKED);
	irq_spinlock_release(&ioapic_lock, flags);
}

static void ioapic_do_install(struct irq_controller *ctrl,
		uintptr_t ctrl_data, uint8_t vector) {
	(void)ctrl;
	uint32_t index;
	struct ioapic_instance *ioapic = ioapic_resolve(ctrl_data, &index);
	uint32_t low = vector | IOAPIC_REDIR_MASKED;
	if(ctrl_data & IOAPIC_CTRL_ACTIVE_LOW) low |= IOAPIC_REDIR_ACTIVE;
	if(ctrl_data & IOAPIC_CTRL_LEVEL) low |= IOAPIC_REDIR_TRIGGER;

	irq_flags_t flags = irq_spinlock_acquire(&ioapic_lock);
	ioapic_write_unlocked(ioapic, IOAPIC_REDIR_TBL + index * 2, low);
	ioapic_write_unlocked(ioapic, IOAPIC_REDIR_TBL + index * 2 + 1,
		(uint32_t)ioapic_destination << 24);
	irq_spinlock_release(&ioapic_lock, flags);
}

static void ioapic_do_uninstall(struct irq_controller *ctrl,
		uintptr_t ctrl_data, uint8_t vector) {
	ioapic_do_mask(ctrl, ctrl_data, vector);
}

struct irq_controller g_ioapic_controller = {
	.ack = ioapic_do_ack,
	.mask = ioapic_do_mask,
	.unmask = ioapic_do_unmask,
	.install = ioapic_do_install,
	.uninstall = ioapic_do_uninstall,
};

static int ioapic_route_finish(uint32_t routed_gsi, uint16_t flags,
		uintptr_t *ctrl_data, uint32_t *gsi) {
	if(!ctrl_data || !gsi) return -EINVAL;
	if(!ioapic_gsi_valid(routed_gsi)) return -EINVAL;
	uintptr_t data = routed_gsi;
	if((flags & ACPI_MADT_POLARITY_MASK) == ACPI_MADT_POLARITY_ACTIVE_LOW)
		data |= IOAPIC_CTRL_ACTIVE_LOW;
	if((flags & ACPI_MADT_TRIGGERING_MASK) == ACPI_MADT_TRIGGERING_LEVEL)
		data |= IOAPIC_CTRL_LEVEL;
	*ctrl_data = data;
	*gsi = routed_gsi;
	return 0;
}

int ioapic_isa_irq_route(uint8_t irq, uintptr_t *ctrl_data, uint32_t *gsi) {
	uint32_t routed_gsi;
	uint16_t flags;
	if(acpi_madt_route_isa_irq(&interrupt_topology, irq, &routed_gsi,
			&flags) != 0) return -EINVAL;
	return ioapic_route_finish(routed_gsi, flags, ctrl_data, gsi);
}

int ioapic_sci_irq_route(uint32_t irq, uintptr_t *ctrl_data, uint32_t *gsi) {
	if(irq > UINT8_MAX) return -EINVAL;
	uint32_t routed_gsi;
	uint16_t flags;
	if(acpi_madt_route_sci_irq(&interrupt_topology, (uint8_t)irq, &routed_gsi,
			&flags) != 0) return -EINVAL;
	return ioapic_route_finish(routed_gsi, flags, ctrl_data, gsi);
}

void ioapic_init() {
	uacpi_table tbl;
	if(uacpi_unlikely_error(uacpi_table_find_by_signature("APIC", &tbl)))
		panic("ioapic: can't get MADT table from acpi");
	if(acpi_madt_parse_interrupt_topology(tbl.ptr,
			&interrupt_topology) != 0)
		panic("ioapic: malformed or unsupported MADT interrupt topology");

	uint32_t destination = apic_get_self_id();
	if(destination > UINT8_MAX)
		panic("ioapic: BSP APIC ID %u requires interrupt remapping",
			destination);
	ioapic_destination = destination;

	for(size_t i = 0; i < interrupt_topology.ioapic_count; i++) {
		const struct acpi_madt_ioapic *desc =
			&interrupt_topology.ioapics[i];
		struct ioapic_instance *ioapic = &ioapics[i];
		if(!paging_physical_range_in_direct_map_window(desc->address, MEM_4K))
			panic("ioapic: physical window 0x%x is outside direct map",
				desc->address);
		if(paging_direct_map_set_uc(desc->address, MEM_4K, &ioapic->base) != 0)
			panic("ioapic: failed to map MMIO window at 0x%x", desc->address);
		ioapic->id = desc->id;
		ioapic->gsi_base = desc->gsi_base;

		uint32_t ver = ioapic_read_unlocked(ioapic, IOAPIC_VER);
		uint32_t max_index = (ver >> 16) & 0xff;
		if(max_index > (UINT8_MAX - IOAPIC_REDIR_TBL - 1) / 2)
			panic("ioapic: redirection table exceeds register window");
		ioapic->redir_count = max_index + 1;
		if(ioapic->redir_count > UINT32_MAX - ioapic->gsi_base)
			panic("ioapic: GSI range overflows");

		for(size_t j = 0; j < i; j++) {
			uint32_t start = ioapic->gsi_base;
			uint32_t end = start + ioapic->redir_count;
			uint32_t other_start = ioapics[j].gsi_base;
			uint32_t other_end = other_start + ioapics[j].redir_count;
			if(start < other_end && other_start < end)
				panic("ioapic: overlapping GSI ranges");
		}

		for(uint32_t index = 0; index < ioapic->redir_count; index++) {
			ioapic_write_unlocked(ioapic,
				IOAPIC_REDIR_TBL + index * 2, IOAPIC_REDIR_MASKED);
			ioapic_write_unlocked(ioapic,
				IOAPIC_REDIR_TBL + index * 2 + 1, 0);
		}
		debug_msg("ioapic: id %u, version %x, %u entries, GSI [%u,%u), destination %u\n",
			ioapic->id, ver, ioapic->redir_count, ioapic->gsi_base,
			ioapic->gsi_base + ioapic->redir_count, ioapic_destination);
	}
	ioapic_count = interrupt_topology.ioapic_count;
	for(size_t i = 0; i < interrupt_topology.override_count; i++) {
		if(!ioapic_gsi_valid(interrupt_topology.overrides[i].gsi))
			panic("ioapic: ISO source %u targets unrouted GSI %u",
				interrupt_topology.overrides[i].source,
				interrupt_topology.overrides[i].gsi);
	}
	uacpi_table_unref(&tbl);
}
