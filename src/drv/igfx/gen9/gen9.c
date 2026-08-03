#include <efi/efi.h>

#include <kernel/driver.h>

#include <drv/pci.h>

#include <kernel/log.h>
#include <kernel/io.h>
#include <kernel/paging.h>
#include <kernel/stage_hook.h>

#include <mm/vmem.h>

#include <utils/debug.h>
#include <utils/math_helper.h>
#include <utils/memutils.h>
#include <utils/guid.h>

#include "../igfx_vbt.h"

#define EFI_PLATFORM_GOP_POLICY_PROTOCOL_GUID                                  \
	{0xec2e931b, 0x3281, 0x48a5, {0x81, 0x07, 0xdf, 0x8a, 0x8b, 0xed, 0x3c, 0x5d}}

typedef struct {
	uint32_t revision;
	uint32_t unk_0;
	efi_status_t(EFIAPI *field_8)(efi_handle_t *);
	efi_status_t(EFIAPI *read_vbt)(void **buffer_out, size_t *size_out);
	efi_status_t(EFIAPI *pfunc18)(int *);
	guid_t gop_guid;
} efi_platform_gop_policy_protocol_t;

typedef struct gen9_vbt_capture {
	uintptr_t paddr;
	size_t size;
	uint16_t version;
	uint16_t bdb_version;
	bool checksum_ok;
} gen9_vbt_capture_t;

static gen9_vbt_capture_t protocol_vbt;

#define INTEL_IGD_ASLS 0xfc
#define PCI_CONFIG_EXPANSION_ROM 0x30
#define PCI_EXPANSION_ROM_ENABLE BIT(0)
#define PCI_EXPANSION_ROM_ADDRESS_MASK 0xfffff800U
#define LEGACY_VBIOS_BASE 0xc0000U
#define LEGACY_VBIOS_SIZE 0x20000U

static int hook_read_vbt(void *unused) {
	(void)unused;
	USING(g_efi_system_table->boot_services->locate_protocol, locate_protocol);
	USING(g_efi_system_table->boot_services->allocate_pages, allocate_pages);
	USING(g_efi_system_table->boot_services->free_pool, free_pool);

	guid_t pgpp_guid = EFI_PLATFORM_GOP_POLICY_PROTOCOL_GUID;
	efi_platform_gop_policy_protocol_t *pgpp = NULL;

	efi_status_t status = 0;

	status = locate_protocol(&pgpp_guid, NULL, (void **)&pgpp);
	if(EFI_ERROR(status)) {
		printk("igfx-gen9@hook_read_vbt: locate_protocol failed\n");
		return 0;
	}

	if(!pgpp || !pgpp->read_vbt) {
		printk("igfx-gen9@hook_read_vbt: protocol has no read_vbt method\n");
		return 0;
	}

	void *data = NULL;
	size_t data_size = 0;
	status = pgpp->read_vbt(&data, &data_size);
	if(EFI_ERROR(status) || !data || !data_size) {
		printk("igfx-gen9@hook_read_vbt: read_vbt failed\n");
		if(data) free_pool(data);
		return 0;
	}
	if(data_size > IGFX_VBT_SIZE_MAX) {
		printk("igfx-gen9@hook_read_vbt: invalid VBT container size %lu\n",
			data_size);
		free_pool(data);
		return 0;
	}
	igfx_vbt_view_t view;
	size_t vbt_offset = 0;
	if(igfx_vbt_validate(data, data_size, &view) != 0
			&& igfx_vbt_find(data, data_size, &view, &vbt_offset) != 0) {
		printk("igfx-gen9@hook_read_vbt: protocol buffer contains no valid VBT "
			"size=%lu\n", data_size);
		free_pool(data);
		return 0;
	}

	size_t nr_pages = math_roundup(view.size, MEM_4K) / MEM_4K;
	uintptr_t vbt_paddr = 0;
	status = allocate_pages(
			EfiAllocateAnyPages, EfiLoaderData, nr_pages, (void **)&vbt_paddr);
	if(EFI_ERROR(status) || !vbt_paddr) {
		printk("igfx-gen9@hook_read_vbt: allocate_pages failed\n");
		free_pool(data);
		return 0;
	}

	memcpy((void *)vbt_paddr, (const uint8_t *)data + vbt_offset, view.size);
	protocol_vbt = (gen9_vbt_capture_t) {
		.paddr = vbt_paddr,
		.size = view.size,
		.version = view.version,
		.bdb_version = view.bdb_version,
		.checksum_ok = view.checksum_ok,
	};

	free_pool(data);
	printk("igfx-gen9@hook_read_vbt: captured valid VBT offset=0x%lx size=%lu "
		"version=0x%04x bdb=%u checksum=%s\n", vbt_offset, protocol_vbt.size,
		protocol_vbt.version, protocol_vbt.bdb_version,
		protocol_vbt.checksum_ok ? "ok" : "bad");
	return 0;
}

DEFINE_STAGE_HOOK(read_vbt, STAGE_HOOK_BEFORE_HIGHER_HALF, 100,
	hook_read_vbt);

static const char *opregion_source_name(igfx_opregion_vbt_kind_t kind) {
	switch(kind) {
	case IGFX_OPREGION_VBT_RVDA_ABSOLUTE: return "opregion-rvda-absolute";
	case IGFX_OPREGION_VBT_RVDA_RELATIVE: return "opregion-rvda-relative";
	case IGFX_OPREGION_VBT_MAILBOX4: return "opregion-mailbox4";
	default: return "opregion-unknown";
	}
}

static void compare_protocol_vbt(const char *source,
	const igfx_vbt_view_t *candidate) {
	uint64_t fingerprint = igfx_vbt_fingerprint(candidate);
	printk("igfx-gen9: VBT source=%s size=%lu version=0x%04x bdb=%u "
		"checksum=%s fingerprint=0x%016lx\n", source, candidate->size,
		candidate->version, candidate->bdb_version,
		candidate->checksum_ok ? "ok" : "bad", fingerprint);
	if(!protocol_vbt.paddr || !protocol_vbt.size) {
		printk("igfx-gen9: VBT compare %s/protocol unavailable\n", source);
		return;
	}

	igfx_vbt_view_t protocol;
	const uint8_t *bytes = (const uint8_t *)vmem_higher_half(protocol_vbt.paddr);
	if(igfx_vbt_validate(bytes, protocol_vbt.size, &protocol) != 0) {
		printk("igfx-gen9: retained protocol VBT failed revalidation\n");
		return;
	}
	igfx_vbt_compare_result_t comparison;
	if(igfx_vbt_compare(candidate, &protocol, &comparison) != 0) return;
	if(comparison.equal) {
		printk("igfx-gen9: VBT compare %s/protocol identical\n", source);
	} else if(comparison.first_difference == comparison.left_size
			|| comparison.first_difference == comparison.right_size) {
		printk("igfx-gen9: VBT compare %s/protocol differs by length "
			"source=%lu protocol=%lu\n", source, comparison.left_size,
			comparison.right_size);
	} else {
		printk("igfx-gen9: VBT compare %s/protocol differs source=%lu "
			"protocol=%lu first=0x%lx\n", source, comparison.left_size,
			comparison.right_size, comparison.first_difference);
	}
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
		compare_protocol_vbt(opregion_source_name(location.kind), &embedded);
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
		compare_protocol_vbt(opregion_source_name(location.kind), &external);
		return true;
	}

	/* Broken RVDA metadata must not hide a valid fixed mailbox VBT. */
	size_t mailbox_capacity = (location.mailboxes & BIT(4)) ? 0x1800U : 0x1c00U;
	if(igfx_vbt_validate(opregion + IGFX_OPREGION_VBT_OFFSET,
		mailbox_capacity, &embedded) == 0) {
		printk("igfx-gen9: RVDA invalid, using fixed mailbox4 fallback\n");
		compare_protocol_vbt("opregion-mailbox4", &embedded);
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
	compare_protocol_vbt("legacy-vbios", &view);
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
	bool protocol_found = false;
	if(protocol_vbt.paddr && protocol_vbt.size) {
		igfx_vbt_view_t protocol;
		if(igfx_vbt_validate((const void *)vmem_higher_half(protocol_vbt.paddr),
			protocol_vbt.size, &protocol) == 0) {
			protocol_found = true;
			if(!opregion_found) compare_protocol_vbt("protocol", &protocol);
		}
	} else {
		printk("igfx-gen9: protocol VBT unavailable\n");
	}
	if(opregion_found) {
		printk("igfx-gen9: VBT selected source=opregion\n");
	} else if(protocol_found) {
		printk("igfx-gen9: VBT selected source=protocol-fallback\n");
	} else {
		printk("igfx-gen9: VBT selected source=none\n");
	}
	bool rom_found = gen9_try_legacy_rom_vbt(pci_dev);
	printk("igfx-gen9: VBT alternate sources opregion=%s legacy-rom=%s\n",
		opregion_found ? "found" : "missing",
		rom_found ? "found" : "missing");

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
