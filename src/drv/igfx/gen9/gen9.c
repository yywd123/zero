#include <efi/efi.h>

#include <kernel/driver.h>

#include <drv/pci.h>

#include <kernel/log.h>
#include <kernel/io.h>
#include <kernel/stage_hook.h>

#include <mm/vmem.h>

#include <utils/debug.h>
#include <utils/math_helper.h>
#include <utils/memutils.h>
#include <utils/guid.h>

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

static uintptr_t vbt_paddr = 0;
static size_t vbt_size = 0;

#define GEN9_VBT_SIZE_MAX MEM_1M

void hook_read_vbt(void *unused) {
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
		return;
	}

	void *data = NULL;
	status = pgpp->read_vbt(&data, &vbt_size);
	if(EFI_ERROR(status) || !data || !vbt_size) {
		printk("igfx-gen9@hook_read_vbt: read_vbt failed\n");
		if(data) free_pool(data);
		return;
	}
	if(vbt_size > GEN9_VBT_SIZE_MAX || vbt_size > SIZE_MAX - MEM_4KMASK) {
		printk("igfx-gen9@hook_read_vbt: invalid VBT size %lu\n", vbt_size);
		free_pool(data);
		vbt_size = 0;
		return;
	}

	size_t nr_pages = math_roundup(vbt_size, MEM_4K) / MEM_4K;
	status = allocate_pages(
			EfiAllocateAnyPages, EfiLoaderData, nr_pages, (void **)&vbt_paddr);
	if(EFI_ERROR(status) || !vbt_paddr) {
		printk("igfx-gen9@hook_read_vbt: allocate_pages failed\n");
		free_pool(data);
		vbt_size = 0;
		return;
	}

	memcpy((void *)vbt_paddr, data, vbt_size);

	free_pool(data);
	printk("igfx-gen9@hook_read_vbt: got vbt\n");
}

DEFINE_STAGE_HOOK(read_vbt, {STAGE_HOOK_BEFORE_HIGHER_HALF, hook_read_vbt});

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
	if(!pci_device_get_bar_info(pci_dev, 2, &fb_bar)
		 || (fb_bar.flags & PCI_BAR_INFO_IO) || fb_bar.size == 0
		 || fb_bar.addr > UINTPTR_MAX - (fb_bar.size - 1)) {
		printk("igfx-gen9: BAR2 framebuffer aperture is unavailable\n");
		return 0;
	}
	printk("igfx-gen9: fb=>0x%lx-0x%lx\n",
				 fb_bar.addr,
				 fb_bar.addr + fb_bar.size - 1);

	uint8_t *vbt = (uint8_t *)vmem_higher_half(vbt_paddr);

	if(vbt_paddr && vbt_size) {
		printk("igfx-gen9: got vbt at %p, size %ld bytes\n", vbt, vbt_size);
		size_t preview = math_min(vbt_size, (size_t)4);
		for(size_t i = 0; i < preview; ++i) {
			printk("igfx-gen9: %p=>0x%02x(%c)\n", vbt + i, vbt[i], vbt[i]);
		}
	} else {
		printk("igfx-gen9: could not get vbt\n");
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
