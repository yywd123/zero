#include <kernel/driver.h>

#include <drv/pci.h>

#include <kernel/log.h>
#include <kernel/io.h>
#include <kernel/paging.h>

#include <mm/vmem.h>

#include <utils/debug.h>

#include "../igfx_vbt.h"

#define INTEL_IGD_ASLS 0xfc
#define PCI_CONFIG_EXPANSION_ROM 0x30
#define PCI_EXPANSION_ROM_ENABLE BIT(0)
#define PCI_EXPANSION_ROM_ADDRESS_MASK 0xfffff800U
#define LEGACY_VBIOS_BASE 0xc0000U
#define LEGACY_VBIOS_SIZE 0x20000U

static const char *opregion_source_name(igfx_opregion_vbt_kind_t kind) {
	switch(kind) {
	case IGFX_OPREGION_VBT_RVDA_ABSOLUTE: return "opregion-rvda-absolute";
	case IGFX_OPREGION_VBT_RVDA_RELATIVE: return "opregion-rvda-relative";
	case IGFX_OPREGION_VBT_MAILBOX4: return "opregion-mailbox4";
	default: return "opregion-unknown";
	}
}

static void log_vbt_source(const char *source, const igfx_vbt_view_t *candidate) {
	uint64_t fingerprint = igfx_vbt_fingerprint(candidate);
	printk("igfx-gen9: VBT source=%s size=%lu version=0x%04x bdb=%u "
		"checksum=%s fingerprint=0x%016lx\n", source, candidate->size,
		candidate->version, candidate->bdb_version,
		candidate->checksum_ok ? "ok" : "bad", fingerprint);
}

static bool gen9_try_opregion_vbt(pci_device_t *pci_dev) {
	uint32_t asls_raw = pci_read_config_segment(pci_dev->segment, pci_dev->bus,
		pci_dev->dev, pci_dev->func, INTEL_IGD_ASLS, 4);
	uint32_t asls = asls_raw;
	printk("igfx-gen9: ASLS config[0xfc]=0x%08x\n", asls_raw);
	if(asls_raw == 0 || asls_raw == UINT32_MAX
			|| !paging_physical_range_in_direct_map_window(asls,
				IGFX_OPREGION_SIZE)) {
		printk("igfx-gen9: OpRegion unavailable\n");
		return false;
	}

	const uint8_t *opregion = (const uint8_t *)vmem_higher_half((uintptr_t)asls);
	igfx_opregion_vbt_location_t location;
	igfx_vbt_view_t embedded;
	int ret = igfx_opregion_find_vbt(opregion, IGFX_OPREGION_SIZE,
		&location, &embedded);
	if(ret != 0) {
		printk("igfx-gen9: OpRegion invalid or contains no VBT error=%d\n", ret);
		return false;
	}
	printk("igfx-gen9: OpRegion version=%u.%u.%u mailboxes=0x%08x\n",
		location.major, location.minor, location.revision, location.mailboxes);

	if(location.kind == IGFX_OPREGION_VBT_MAILBOX4) {
		log_vbt_source(opregion_source_name(location.kind), &embedded);
		return true;
	}

	uint64_t physical = location.address_or_offset;
	if(location.kind == IGFX_OPREGION_VBT_RVDA_RELATIVE) {
		if(location.address_or_offset > UINTPTR_MAX - asls) {
			printk("igfx-gen9: relative RVDA address overflow\n");
			return false;
		}
		physical += asls;
	}
	if(physical > UINTPTR_MAX
			|| !paging_physical_range_in_direct_map_window((uintptr_t)physical,
				location.available)) {
		printk("igfx-gen9: RVDA range unavailable address=0x%lx size=%lu\n",
			physical, location.available);
		return false;
	}
	igfx_vbt_view_t external;
	if(igfx_vbt_validate((const void *)vmem_higher_half((uintptr_t)physical),
		location.available, &external) == 0) {
		log_vbt_source(opregion_source_name(location.kind), &external);
		return true;
	}

	/* Broken RVDA metadata must not hide a valid fixed mailbox VBT. */
	size_t mailbox_capacity = (location.mailboxes & BIT(4)) ? 0x1800U : 0x1c00U;
	if(igfx_vbt_validate(opregion + IGFX_OPREGION_VBT_OFFSET,
		mailbox_capacity, &embedded) == 0) {
		printk("igfx-gen9: RVDA invalid, using fixed mailbox4 fallback\n");
		log_vbt_source("opregion-mailbox4", &embedded);
		return true;
	}
	printk("igfx-gen9: RVDA and mailbox4 VBT are invalid\n");
	return false;
}

static bool gen9_try_legacy_rom_vbt(pci_device_t *pci_dev) {
	uint32_t rom_bar = pci_read_config_segment(pci_dev->segment, pci_dev->bus,
		pci_dev->dev, pci_dev->func, PCI_CONFIG_EXPANSION_ROM, 4);
	printk("igfx-gen9: expansion ROM BAR=0x%08x enabled=%s\n", rom_bar,
		(rom_bar != UINT32_MAX && (rom_bar & PCI_EXPANSION_ROM_ENABLE))
			? "yes" : "no");
	if(rom_bar != 0 && rom_bar != UINT32_MAX
			&& (rom_bar & PCI_EXPANSION_ROM_ENABLE)) {
		uintptr_t base = rom_bar & PCI_EXPANSION_ROM_ADDRESS_MASK;
		printk("igfx-gen9: enabled expansion ROM at 0x%lx not read: "
			"firmware supplied no trustworthy length\n", base);
	}

	if(!paging_physical_range_in_direct_map_window(LEGACY_VBIOS_BASE,
		LEGACY_VBIOS_SIZE)) return false;
	igfx_vbt_view_t view;
	size_t offset;
	int ret = igfx_pci_rom_find_vbt(
		(const void *)vmem_higher_half(LEGACY_VBIOS_BASE),
		LEGACY_VBIOS_SIZE, pci_dev->vendor_id, pci_dev->device_id, &view, &offset);
	if(ret != 0) {
		printk("igfx-gen9: legacy VBIOS shadow contains no matching VBT "
			"error=%d\n", ret);
		return false;
	}
	printk("igfx-gen9: legacy VBIOS VBT offset=0x%lx\n", offset);
	log_vbt_source("legacy-vbios", &view);
	return true;
}

static int gen9_probe(device_t *dev) {
	pci_device_t *pci_dev = container_of(dev, pci_device_t, meta);

	printk(
			"igfx-gen9: Intel Gen9 GPU at %02x:%02x.%x device_id=0x%04x rev=0x%02x\n",
			pci_dev->bus,
			pci_dev->dev,
			pci_dev->func,
			pci_dev->device_id,
			pci_dev->revision);

	uintptr_t mmio_bar = pci_device_get_bar(pci_dev, 0);
	if(mmio_bar == 0) {
		printk("igfx-gen9: BAR0 not assigned\n");
		return 0;
	}

	uintptr_t mmio_paddr = PCI_BAR_MMIO_ADDRESS(mmio_bar);
	printk("igfx-gen9: mmio physical base=0x%lx\n", mmio_paddr);

	pci_bar_info_t fb_bar;
	if(!pci_device_probe_bar_info(pci_dev, 2, &fb_bar)
		 || (fb_bar.flags & PCI_BAR_INFO_IO) || fb_bar.size == 0
		 || fb_bar.addr > UINTPTR_MAX - (fb_bar.size - 1)) {
		printk("igfx-gen9: BAR2 framebuffer aperture is unavailable\n");
		return 0;
	}
	printk("igfx-gen9: fb=>0x%lx-0x%lx\n",
				 fb_bar.addr,
				 fb_bar.addr + fb_bar.size - 1);

	bool opregion_found = gen9_try_opregion_vbt(pci_dev);
	bool rom_found = false;
	if(opregion_found) {
		printk("igfx-gen9: VBT selected source=opregion\n");
	} else {
		rom_found = gen9_try_legacy_rom_vbt(pci_dev);
		printk("igfx-gen9: VBT selected source=%s\n",
			rom_found ? "legacy-vbios" : "none");
	}

	/* 当前仅收集诊断信息，完成设备初始化前不占用正式 driver binding。 */
	return 0;
}

#define IGFX_GEN9_MAKEID(id)                                                   \
	{.vendor = 0x8086, .device = (id), .class = 0x000003, .class_mask = 0xffffff}

static pci_device_id_t gen9_ids[] = {
		IGFX_GEN9_MAKEID(0x1902),
		IGFX_GEN9_MAKEID(0x1906),
		IGFX_GEN9_MAKEID(0x190b),
		IGFX_GEN9_MAKEID(0x190e),
		IGFX_GEN9_MAKEID(0x1912),
		IGFX_GEN9_MAKEID(0x1913),
		IGFX_GEN9_MAKEID(0x1916),
		IGFX_GEN9_MAKEID(0x191b),
		IGFX_GEN9_MAKEID(0x191d),
		IGFX_GEN9_MAKEID(0x191e),
		IGFX_GEN9_MAKEID(0x1921),
		IGFX_GEN9_MAKEID(0x1923),
		IGFX_GEN9_MAKEID(0x1926),
		IGFX_GEN9_MAKEID(0x1927),
		IGFX_GEN9_MAKEID(0x192b),
		IGFX_GEN9_MAKEID(0x192d),
		IGFX_GEN9_MAKEID(0x1932),
		IGFX_GEN9_MAKEID(0x193a),
		IGFX_GEN9_MAKEID(0x193b),
		IGFX_GEN9_MAKEID(0x193d),
		IGFX_GEN9_MAKEID(0x5902),
		IGFX_GEN9_MAKEID(0x5906),
		IGFX_GEN9_MAKEID(0x5908),
		IGFX_GEN9_MAKEID(0x590a),
		IGFX_GEN9_MAKEID(0x590b),
		IGFX_GEN9_MAKEID(0x590e),
		IGFX_GEN9_MAKEID(0x5912),
		IGFX_GEN9_MAKEID(0x5913),
		IGFX_GEN9_MAKEID(0x5915),
		IGFX_GEN9_MAKEID(0x5916),
		IGFX_GEN9_MAKEID(0x5917),
		IGFX_GEN9_MAKEID(0x591a),
		IGFX_GEN9_MAKEID(0x591b),
		IGFX_GEN9_MAKEID(0x591d),
		IGFX_GEN9_MAKEID(0x591e),
		IGFX_GEN9_MAKEID(0x5921),
		IGFX_GEN9_MAKEID(0x5923),
		IGFX_GEN9_MAKEID(0x5926),
		IGFX_GEN9_MAKEID(0x5927),
		IGFX_GEN9_MAKEID(0x593b),
		{},
};

BUILTIN_DRIVER(gen9,
							 {
									 .name = "igfx-gen9",
									 .bus_name = "pci",
									 .id_table = gen9_ids,
									 .probe = gen9_probe,
							 });
