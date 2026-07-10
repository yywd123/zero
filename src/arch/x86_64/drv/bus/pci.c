#include <drv/pci.h>

#include <kernel/io.h>

#include <mm/vmem.h>

#include <utils/debug.h>

#include <uacpi/tables.h>
#include <uacpi/acpi.h>

static bool ecam_available = false;
static uintptr_t ecam_base = 0;
static int ecam_start_bus = 0;
static int ecam_end_bus = 0;

static void pci_init_ecam(void) {
	uacpi_table tbl;
	if(uacpi_unlikely_error(uacpi_table_find_by_signature("MCFG", &tbl)))
		return;

	struct acpi_mcfg *mcfg = tbl.ptr;
	struct acpi_mcfg_allocation *entry = mcfg->entries;

	ecam_base = vmem_higher_half(entry->address);
	ecam_start_bus = entry->start_bus;
	ecam_end_bus = entry->end_bus;
	ecam_available = true;

	debug_msg("pci: ECAM at %lx, bus %d-%d", ecam_base, ecam_start_bus, ecam_end_bus);
}

void pci_do_arch_init(void) {
	pci_init_ecam();
}

uint32_t pci_read_config(
		uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, int width) {
	if(ecam_available && bus >= ecam_start_bus && bus <= ecam_end_bus) {
		uintptr_t addr = ecam_base + ((uintptr_t)bus << 20) + ((uintptr_t)dev << 15)
										 + ((uintptr_t)func << 12) + offset;

		switch(width) {
			case 1: return mmio_read8(addr, 0);
			case 2: return mmio_read16(addr, 0);
			case 4: return mmio_read32(addr, 0);
			default: return 0;
		}
	}

	io_write32(0xcf8,
						 0x80000000 | (bus << 16) | (dev << 11) | (func << 8)
								 | (offset & ~3));
	uint32_t val = io_read32(0xcfc);

	switch(width) {
		case 1: return (val >> ((offset & 3) * 8)) & 0xff;
		case 2: return (val >> ((offset & 2) * 8)) & 0xffff;
		case 4: return val;
		default: return 0;
	}
}

void pci_write_config(uint8_t bus,
											uint8_t dev,
											uint8_t func,
											uint8_t offset,
											uint32_t val,
											int width) {
	if(ecam_available && bus >= ecam_start_bus && bus <= ecam_end_bus) {
		uintptr_t addr = ecam_base + ((uintptr_t)bus << 20) + ((uintptr_t)dev << 15)
										 + ((uintptr_t)func << 12) + offset;

		switch(width) {
			case 1: mmio_write8(addr, 0, val); return;
			case 2: mmio_write16(addr, 0, val); return;
			case 4: mmio_write32(addr, 0, val); return;
		}
		return;
	}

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
}
