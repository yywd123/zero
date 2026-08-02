#include <drv/pci.h>

#include <kernel/io.h>
#include <kernel/paging.h>

#include <acpi/acpi.h>

#include <mm/vmem.h>

#include <utils/debug.h>

#include <uacpi/tables.h>
#include <uacpi/acpi.h>

static struct acpi_mcfg_allocation *ecam_allocations;
static size_t nr_ecam_allocations;
static irq_spinlock_t pci_legacy_config_lock;

static struct acpi_mcfg_allocation *pci_find_ecam(
		uint16_t segment, uint8_t bus) {
	for(size_t i = 0; i < nr_ecam_allocations; i++) {
		struct acpi_mcfg_allocation *entry = &ecam_allocations[i];
		if(entry->segment == segment && bus >= entry->start_bus
				&& bus <= entry->end_bus)
			return entry;
	}
	return NULL;
}

static void pci_init_ecam(void) {
	uacpi_table tbl;
	if(uacpi_unlikely_error(uacpi_table_find_by_signature("MCFG", &tbl)))
		return;

	struct acpi_mcfg *mcfg = tbl.ptr;
	if(!mcfg || mcfg->hdr.length < sizeof(*mcfg)
			|| (mcfg->hdr.length - sizeof(*mcfg)) % sizeof(*mcfg->entries) != 0)
		panic("pci: malformed MCFG length");

	nr_ecam_allocations =
		(mcfg->hdr.length - sizeof(*mcfg)) / sizeof(*mcfg->entries);
	if(nr_ecam_allocations == 0)
		panic("pci: MCFG contains no allocations");
	ecam_allocations = mcfg->entries;

	for(size_t i = 0; i < nr_ecam_allocations; i++) {
		struct acpi_mcfg_allocation *entry = &ecam_allocations[i];
		if(entry->address == 0 || (entry->address & (MEM_1M - 1))
				|| entry->start_bus > entry->end_bus)
			panic("pci: invalid MCFG allocation %lu", i);
		size_t window_size =
			((size_t)entry->end_bus - entry->start_bus + 1) << 20;
		if(!paging_physical_range_in_direct_map_window(entry->address, window_size))
			panic("pci: invalid MCFG allocation %lu", i);
		uintptr_t ecam_vaddr;
		if(paging_direct_map_set_uc((uintptr_t)entry->address,
				window_size, &ecam_vaddr) != 0)
			panic("pci: failed to map ECAM allocation %lu", i);
		for(size_t j = 0; j < i; j++) {
			struct acpi_mcfg_allocation *other = &ecam_allocations[j];
			if(entry->segment == other->segment
					&& entry->start_bus <= other->end_bus
					&& other->start_bus <= entry->end_bus)
				panic("pci: overlapping MCFG allocations %lu and %lu", j, i);
		}
		debug_msg("pci: ECAM segment %u at %lx, bus %u-%u\n",
			entry->segment, entry->address, entry->start_bus, entry->end_bus);
	}
}

void pci_config_access_init_arch(void) {
	pci_init_ecam();
}

bool pci_config_available(uint16_t segment, uint8_t bus) {
	return pci_find_ecam(segment, bus) != NULL || segment == 0;
}

size_t pci_config_space_size(uint16_t segment, uint8_t bus) {
	if(pci_find_ecam(segment, bus)) return 4096;
	return segment == 0 ? 256 : 0;
}

uint32_t pci_read_config_segment(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func, uint16_t offset, int width) {
	size_t config_size = pci_config_space_size(segment, bus);
	if((width != 1 && width != 2 && width != 4) || config_size == 0
			|| dev >= 32 || func >= 8 || (offset & (width - 1)) != 0
			|| offset > config_size - (size_t)width)
		return UINT32_MAX;
	struct acpi_mcfg_allocation *ecam = pci_find_ecam(segment, bus);
	if(ecam) {
		uintptr_t addr = vmem_higher_half((uintptr_t)ecam->address)
				+ ((uintptr_t)(bus - ecam->start_bus) << 20)
				+ ((uintptr_t)dev << 15)
										 + ((uintptr_t)func << 12) + offset;

		switch(width) {
			case 1: return mmio_read8(addr, 0);
			case 2: return mmio_read16(addr, 0);
			case 4: return mmio_read32(addr, 0);
			default: return 0;
		}
	}
	if(segment != 0 || offset >= 256) return UINT32_MAX;

	irq_flags_t irq_flags = irq_spinlock_acquire(&pci_legacy_config_lock);
	io_write32(0xcf8,
						 0x80000000 | (bus << 16) | (dev << 11) | (func << 8)
								 | (offset & ~3));
	uint32_t val = io_read32(0xcfc);
	irq_spinlock_release(&pci_legacy_config_lock, irq_flags);

	switch(width) {
		case 1: return (val >> ((offset & 3) * 8)) & 0xff;
		case 2: return (val >> ((offset & 2) * 8)) & 0xffff;
		case 4: return val;
		default: return 0;
	}
}

uint32_t pci_read_config(
		uint8_t bus, uint8_t dev, uint8_t func, uint16_t offset, int width) {
	return pci_read_config_segment(0, bus, dev, func, offset, width);
}

void pci_write_config_segment(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func, uint16_t offset, uint32_t val, int width) {
	size_t config_size = pci_config_space_size(segment, bus);
	if((width != 1 && width != 2 && width != 4) || config_size == 0
			|| dev >= 32 || func >= 8 || (offset & (width - 1)) != 0
			|| offset > config_size - (size_t)width)
		return;
	struct acpi_mcfg_allocation *ecam = pci_find_ecam(segment, bus);
	if(ecam) {
		uintptr_t addr = vmem_higher_half((uintptr_t)ecam->address)
				+ ((uintptr_t)(bus - ecam->start_bus) << 20)
				+ ((uintptr_t)dev << 15)
										 + ((uintptr_t)func << 12) + offset;

		switch(width) {
			case 1: mmio_write8(addr, 0, val); return;
			case 2: mmio_write16(addr, 0, val); return;
			case 4: mmio_write32(addr, 0, val); return;
		}
		return;
	}
	if(segment != 0 || offset >= 256) return;

	irq_flags_t irq_flags = irq_spinlock_acquire(&pci_legacy_config_lock);
	io_write32(0xcf8,
						 0x80000000 | (bus << 16) | (dev << 11) | (func << 8)
								 | (offset & ~3));
	uint32_t old = io_read32(0xcfc);

	switch(width) {
		case 1: {
			uint32_t shift = (offset & 3) * 8;
			val = (old & ~(0xff << shift)) | ((val & 0xff) << shift);
			break;
		}
		case 2: {
			uint32_t shift = (offset & 2) * 8;
			val = (old & ~(0xffff << shift)) | ((val & 0xffff) << shift);
			break;
		}
	}

	io_write32(0xcfc, val);
	irq_spinlock_release(&pci_legacy_config_lock, irq_flags);
}

void pci_write_config(uint8_t bus, uint8_t dev, uint8_t func, uint16_t offset,
		uint32_t val, int width) {
	pci_write_config_segment(0, bus, dev, func, offset, val, width);
}
