#include <kernel/driver.h>
#include <drv/bochs_vga.h>
#include <drv/pci.h>
#include <acpi/acpi.h>

#include <kernel/log.h>
#include <kernel/io.h>

#include <mm/vmem.h>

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
	if(!pci_device_get_bar_info(pci_dev, 0, &fb_info)
			|| (fb_info.flags & PCI_BAR_INFO_IO)) {
		if(!pci_device_get_bar_info(pci_dev, 2, &fb_info)
				|| (fb_info.flags & PCI_BAR_INFO_IO)) {
			printk("bochs_vga: no usable framebuffer BAR\n");
			return 0;
		}
	}
	if(fb_info.addr == 0 || fb_info.size == 0
			|| !acpi_physical_range_mapped(fb_info.addr, fb_info.size)) {
		printk("bochs_vga: framebuffer BAR is invalid or outside direct map\n");
		return 0;
	}

	printk("bochs_vga: framebuffer physical range 0x%lx-0x%lx\n",
		fb_info.addr, fb_info.addr + fb_info.size - 1);
	
	/* 当前只做诊断，尚未创建可用的 display/framebuffer 设备。 */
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
