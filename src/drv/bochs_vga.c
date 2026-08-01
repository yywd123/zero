#include <kernel/driver.h>
#include <drv/bochs_vga.h>
#include <drv/pci.h>

#include <kernel/log.h>
#include <kernel/io.h>
#include <kernel/paging.h>
#include <kernel/device_catalog_bootstrap.h>
#include <kernel/device_claim_profile_backend.h>
#include <kernel/physical_resource_registry.h>


static void vbe_write(uint16_t index, uint16_t val) {
	io_write16(VBE_DISPI_IOPORT_INDEX, index);
	io_write16(VBE_DISPI_IOPORT_DATA, val);
}

static uint16_t vbe_read(uint16_t index) {
	io_write16(VBE_DISPI_IOPORT_INDEX, index);
	return io_read16(VBE_DISPI_IOPORT_DATA);
}

__maybe_unused static void put_pixel32(uint32_t *fb, int x, int y, int stride,
                        uint8_t r, uint8_t g, uint8_t b) {
	fb[y * stride + x] = (uint32_t)b | ((uint32_t)g << 8) | ((uint32_t)r << 16);
}

__maybe_unused static void bochs_vga_set_resolution(int16_t width, int16_t height, int16_t bpp) {
	vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);

	vbe_write(VBE_DISPI_INDEX_XRES, width);
	vbe_write(VBE_DISPI_INDEX_YRES, height);
	vbe_write(VBE_DISPI_INDEX_BPP, bpp);

	vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);
}

static int bochs_vga_probe(device_t *dev) {
	pci_device_t *pci_dev = container_of(dev, pci_device_t, meta);

	uint16_t id = vbe_read(VBE_DISPI_INDEX_ID);
	printk("bochs_vga: VBE ID=0x%04x\n", id);
	if(id < VBE_DISPI_ID(3)) {
		printk("bochs_vga: no BGA found or BGA too old\n");
		return -ENODEV;
	}

	int xres = vbe_read(VBE_DISPI_INDEX_XRES);
	int yres = vbe_read(VBE_DISPI_INDEX_YRES);
	int bpp_read = vbe_read(VBE_DISPI_INDEX_BPP);
	uint16_t mem_64k = vbe_read(VBE_DISPI_INDEX_VIDEO_MEMORY_64K);
	printk("bochs_vga: mode %dx%dx%d, mem=%dKB\n",
		xres, yres, bpp_read, mem_64k * 64);

	pci_bar_info_t fb_info;
	if(!pci_device_probe_bar_info(pci_dev, 0, &fb_info)
			|| (fb_info.flags & PCI_BAR_INFO_IO)) {
		if(!pci_device_probe_bar_info(pci_dev, 2, &fb_info)
				|| (fb_info.flags & PCI_BAR_INFO_IO)) {
			printk("bochs_vga: no usable framebuffer BAR\n");
			return 0;
		}
	}
	if(fb_info.addr == 0 || fb_info.size < MEM_4K
			|| !paging_physical_range_in_direct_map_window(
				fb_info.addr, fb_info.size)) {
		printk("bochs_vga: framebuffer BAR is invalid or outside direct map\n");
		return 0;
	}

	printk("bochs_vga: framebuffer physical range 0x%lx-0x%lx\n",
		fb_info.addr, fb_info.addr + fb_info.size - 1);
#ifndef ZERO_HOST_TEST
	uint16_t command = pci_read_config_segment(pci_dev->segment, pci_dev->bus,
		pci_dev->dev, pci_dev->func, PCI_CONFIG_COMMAND, 2);
	if(command & PCI_COMMAND_BUS_MASTER) {
		pci_write_config_segment(pci_dev->segment, pci_dev->bus, pci_dev->dev,
			pci_dev->func, PCI_CONFIG_COMMAND,
			command & ~PCI_COMMAND_BUS_MASTER, 2);
		command = pci_read_config_segment(pci_dev->segment, pci_dev->bus,
			pci_dev->dev, pci_dev->func, PCI_CONFIG_COMMAND, 2);
		if(command & PCI_COMMAND_BUS_MASTER) {
			printk("bochs_vga: could not disable PCI bus master\n");
			return -EPERM;
		}
	}
	if(!(command & PCI_COMMAND_MEMORY_SPACE)) return -EPERM;
	uintptr_t scratch = (fb_info.addr + fb_info.size - MEM_4K) & ~MEM_4KMASK;
	if(scratch < fb_info.addr || scratch > fb_info.addr + fb_info.size - MEM_4K)
		return -ERANGE;
	int ret = paging_direct_map_quarantine_mmio(scratch, MEM_4K);
	if(ret != 0) {
		printk("bochs_vga: framebuffer scratch quarantine failed error=%d\n", ret);
		return ret;
	}
	uintptr_t forbidden_alias;
	if(paging_direct_map_set_uc(scratch, MEM_4K, &forbidden_alias) == 0
			|| !paging_direct_map_range_quarantined(scratch, MEM_4K)) {
		printk("bochs_vga: quarantine allowed direct-map alias restoration\n");
		return -EIO;
	}
	physical_resource_identity_t identity = {
		.bytes = { [0] = 2, [15] = 2 ^ 0x5a },
	};
	ret = physical_resource_registry_publish(
		&(physical_resource_publication_t) {
			.device_identity = identity,
			.device_generation = 1,
			.resource_identity = 21,
			.physical_base = scratch,
			.length = MEM_4K,
			.page_granularity = MEM_4K,
			.cache_policy = PHYSICAL_RESOURCE_CACHE_UC,
			.flags = PHYSICAL_RESOURCE_FLAG_DIRECT_MAP_QUARANTINED,
		});
	if(ret != 0) {
		printk("bochs_vga: framebuffer scratch publication failed error=%d\n", ret);
		return ret;
	}
	device_discovery_publication_t publication;
	device_claim_profile_bochs_vga_publication(scratch, MEM_4K, &publication);
	ret = device_catalog_bootstrap_publish(&publication);
	if(ret != 0) return ret;
	printk("bochs_vga: published quarantined scratch page at 0x%lx\n", scratch);
	return 1;
#endif
	return 0;
}

static pci_device_id_t bochs_vga_ids[] = {
	{ 0x1234, 0x1111, 0, 0, 0, 0 },
	{},
};

BUILTIN_DRIVER(bochs_vga, {
	.name = "bochs_vga",
	.bus_name = "pci",
	.id_table = bochs_vga_ids,
	.probe = bochs_vga_probe,
});
