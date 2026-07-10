#include <drv/driver.h>
#include <drv/ahci.h>
#include <kernel/log.h>
#include <kernel/io.h>
#include <kernel/clocksource.h>

#include <drv/pci.h>

#include <mm/kmalloc.h>
#include <mm/vmem.h>

#include <utils/memutils.h>
#include <utils/boot_cmdline.h>

#include <kernel_meta.h>

static slub_cache_t *ahci_cache_256;
static slub_cache_t *ahci_cache_512;
static slub_cache_t *ahci_cache_1024;

static void ensure_slub_caches(void) {
	if(!ahci_cache_256)
		ahci_cache_256  = kmalloc_get_cache(256,  SLUB_DMA32);
	if(!ahci_cache_512)
		ahci_cache_512  = kmalloc_get_cache(512,  SLUB_DMA32);
	if(!ahci_cache_1024)
		ahci_cache_1024 = kmalloc_get_cache(1024, SLUB_DMA32);
}

#define AHCI_PORT_OFF(port)  (0x100 + (port) * 0x80)

static uint32_t port_read(uintptr_t abar, int port, uint32_t reg) {
	return mmio_read32(abar, AHCI_PORT_OFF(port) + reg);
}

static void port_write(uintptr_t abar, int port, uint32_t reg, uint32_t val) {
	mmio_write32(abar, AHCI_PORT_OFF(port) + reg, val);
}

static int port_poll_clear(uintptr_t abar, int port, uint32_t reg,
	uint32_t mask, uint64_t timeout_ns) {
	uint64_t start = clocksource_ns();
	while(port_read(abar, port, reg) & mask) {
		if(clocksource_ns() - start > timeout_ns)
			return -1;
	}
	return 0;
}

static void port_stop(uintptr_t abar, int port) {
	uint32_t cmd = port_read(abar, port, AHCI_PxCMD);
	cmd &= ~(AHCI_PxCMD_ST | AHCI_PxCMD_FRE);
	port_write(abar, port, AHCI_PxCMD, cmd);
}

static int port_poll_set(uintptr_t abar, int port, uint32_t reg,
	uint32_t mask, uint64_t timeout_ns) {
	uint64_t start = clocksource_ns();
	while(!(port_read(abar, port, reg) & mask)) {
		if(clocksource_ns() - start > timeout_ns)
			return -1;
	}
	return 0;
}

#define AHCI_IDENTIFY_CAP_LBA BIT(9)
#define AHCI_IDENTIFY_CMDSET_W0_BIGLBA BIT(10)

/*
之后可以参考
https://learn.microsoft.com/zh-cn/windows-hardware/drivers/ddi/ata/ns-ata-_identify_device_data
*/
typedef struct __packed {
	uint16_t general_cfg;
	uint16_t chs_cylinders;
	uint16_t unused3;
	uint16_t chs_heads;
	uint16_t unused5[2];
	uint16_t chs_sectors_per_track;
	uint16_t unused7[3];
	uint8_t  serial[20];
	uint16_t unused20[3];
	uint8_t  firmware_rev[8];
	uint8_t  model[40];
	uint16_t unused47[2];
	uint16_t capabilities;
	uint16_t unused50[10];
	uint32_t lba_sectors;
	uint16_t unused62[18];
	uint16_t major_version;
	uint16_t minor_version;
	uint16_t command_set_support[3];
	uint16_t command_set_active[3];
	uint16_t unused84[12];
	uint64_t lba48_sectors;
	uint16_t unused104[2];
	struct {
		uint8_t nr_logical_per_physical : 4;
		uint8_t reserved0 : 4;
		uint8_t reserved1 : 4;
		bool big_logical_sector : 1;
		bool multi_logical_per_physical : 1;
		uint8_t reserved2 : 2;
	} sector_size_desc;
	uint16_t unused107[10];
	uint32_t words_per_logical_sector;
	uint16_t unused119[136];
	uint16_t integrity_crc;
} ahci_identify_packet_t;

static void ahci_get_string(uint16_t *src, char *out, size_t out_len) {
	size_t i;
	size_t max = out_len - 1;
	if (max & 1)
		max--;

	for (i = 0; i < max; i += 2) {
		uint16_t w = *src++;
		out[i] = w >> 8;
		out[i + 1] = w & 0xff;
	}

	while (i > 0 && out[i - 1] == ' ')
		i--;
	out[i] = '\0';
}

static uint64_t ahci_calculate_capacity(ahci_identify_packet_t *packet) {
	uint32_t sector_size = 512;
	uint64_t nr_sector = 0;

	if (packet->sector_size_desc.big_logical_sector) {
		sector_size = packet->words_per_logical_sector * sizeof(uint16_t);
	}

	if (packet->command_set_active[0] & AHCI_IDENTIFY_CMDSET_W0_BIGLBA) {
		nr_sector = packet->lba48_sectors;
	} else if (packet->capabilities & AHCI_IDENTIFY_CAP_LBA) {
		nr_sector = packet->lba_sectors;
	} else {
		nr_sector = packet->chs_cylinders * packet->chs_heads * packet->chs_sectors_per_track;
	}

	return sector_size * nr_sector;
}

static void identify_dump(ahci_identify_packet_t *packet) {
	char serial[21];
	ahci_get_string((uint16_t *)packet->serial, serial, sizeof(serial));
	printk("ahci: serial='%s'\n", serial);

	char firmware_rev[9];
	ahci_get_string((uint16_t *)packet->firmware_rev, firmware_rev, sizeof(firmware_rev));
	printk("ahci: fw='%s'\n", firmware_rev);

	char model[41];
	ahci_get_string((uint16_t *)packet->model, model, sizeof(model));
	printk("ahci: model='%s'\n", model);

	uint64_t capacity = ahci_calculate_capacity(packet);
	printk("ahci: capacity %lu bytes(%.02fmb)\n", capacity, (double)capacity / MEM_1M);
}

static int ahci_probe_port(ahci_ctrl_t *ctrl, int port) {
	uintptr_t abar = ctrl->mmio_base;
	ahci_port_data_t *port_data = &ctrl->port_data[port];

	uint32_t ssts = port_read(abar, port, AHCI_PxSSTS);
	if((ssts & AHCI_PxSSTS_DET_MASK) != AHCI_PxSSTS_DET_PHY_READY)
		return 0;

	printk("ahci: port %d: PHY ready\n", port);

	ensure_slub_caches();

	port_stop(abar, port);
	port_write(abar, port, AHCI_PxSERR, 0xffffffff);
	if(port_poll_clear(abar, port, AHCI_PxCMD,
		AHCI_PxCMD_CR | AHCI_PxCMD_FR, TIME_1MS * 100))
		return -1;

	port_data->cl_paddr = vmem_strip_mask(slub_allocate(ahci_cache_1024));
	port_data->rx_fis_paddr = vmem_strip_mask(slub_allocate(ahci_cache_256));

	memset((void*)vmem_higher_half(port_data->cl_paddr), 0, AHCI_CMDLIST_MEM_SIZE);
	memset((void*)vmem_higher_half(port_data->rx_fis_paddr), 0, AHCI_RxFIS_MEM_SIZE);

	port_write(abar, port, AHCI_PxCLB,  (uint32_t)(port_data->cl_paddr));
	port_write(abar, port, AHCI_PxCLBU, (uint32_t)(port_data->cl_paddr >> 32));
	port_write(abar, port, AHCI_PxFB,   (uint32_t)(port_data->rx_fis_paddr));
	port_write(abar, port, AHCI_PxFBU,  (uint32_t)(port_data->rx_fis_paddr >> 32));
	wmb();

	port_write(abar, port, AHCI_PxCMD,
		port_read(abar, port, AHCI_PxCMD) | AHCI_PxCMD_FRE);
	if(port_poll_set(abar, port, AHCI_PxCMD, AHCI_PxCMD_FR, TIME_1MS * 100)) {
		port_stop(abar, port);
		return -1;
	}

	port_write(abar, port, AHCI_PxCMD,
		port_read(abar, port, AHCI_PxCMD) | AHCI_PxCMD_ST);
	if(port_poll_set(abar, port, AHCI_PxCMD, AHCI_PxCMD_CR, TIME_1MS * 100)) {
		port_stop(abar, port);
		return -1;
	}

	uint32_t sig = port_read(abar, port, AHCI_PxSIG);
	if(sig == 0xeb140101) {
		printk("ahci: port %d: ATAPI, skipping\n", port);
		port_stop(abar, port);
		return -1;
	}
	if(sig == 0x96690101) {
		printk("ahci: port %d: PM, skipping\n", port);
		port_stop(abar, port);
		return -1;
	}

	ahci_cmd_table_t *ct = slub_allocate(ahci_cache_256);
	uintptr_t ct_paddr = vmem_strip_mask((uintptr_t)ct);
	memset(ct, 0, AHCI_CMDTABLE_MEM_SIZE);

	ahci_identify_packet_t *buf = slub_allocate(ahci_cache_512);
	uintptr_t buf_paddr = vmem_strip_mask((uintptr_t)buf);
	memset(buf, 0, sizeof(ahci_identify_packet_t));

	ahci_fis_reg_h2d_t *fis = (ahci_fis_reg_h2d_t *)ct->cfis;
	fis->fis_type = FIS_TYPE_REG_H2D;
	fis->c = 1;
	fis->command = ATA_CMD_IDENTIFY;
	fis->device = 0xE0;

	ahci_prdt_t *prdt = ct->prdt;
	prdt->dba_lo = (uint32_t)buf_paddr;
	prdt->dba_hi = (uint32_t)(buf_paddr >> 32);
	prdt->dbc = 512 - 1;

	wmb();

	void *cl = (void *)vmem_higher_half(port_data->cl_paddr);

	ahci_chead_write_cfl(cl, 0, 5);
	ahci_chead_write_prdtl(cl, 0, 1);
	ahci_chead_write_ctba_lo(cl, 0, ct_paddr);
	ahci_chead_write_ctba_hi(cl, 0, ct_paddr >> 32);
	wmb();

	port_write(abar, port, AHCI_PxCI, 1);

	if(port_poll_clear(abar, port, AHCI_PxCI, 1, TIME_1MS * 100)) {
		printk("ahci: port %d: IDENTIFY timeout\n", port);
		uint32_t serr = port_read(abar, port, AHCI_PxSERR);
		port_write(abar, port, AHCI_PxSERR, serr);
		port_stop(abar, port);
		slub_free(ct);
		slub_free(buf);
		return -1;
	}

	uint32_t tfd = port_read(abar, port, AHCI_PxTFD);
	if(tfd & (AHCI_PxTFD_ERR | AHCI_PxTFD_BSY)) {
		port_stop(abar, port);
		slub_free(ct);
		slub_free(buf);
		return -1;
	}

	mb();

	printk("ahci: port %d: IDENTIFY OK\n", port);
	identify_dump(buf);

	slub_free(ct);
	slub_free(buf);

	return 1;
}

static int ahci_probe(device_t *dev) {
	pci_device_t *pci_dev = container_of(dev, pci_device_t, meta);

	ahci_ctrl_t *ctrl =  kmalloc(sizeof(ahci_ctrl_t), 0);
	ctrl->mmio_base = vmem_higher_half(PCI_BAR_MMIO_ADDRESS(pci_device_get_bar(pci_dev, 5)));
	ctrl->quirks = 0;

	dev->driver_data = ctrl;

	printk("ahci: mmio_base at 0x%lx\n", ctrl->mmio_base);

	uint32_t cap = mmio_read32(ctrl->mmio_base, AHCI_CAP);
	uint32_t pi  = mmio_read32(ctrl->mmio_base, AHCI_PI);

	int nr_ports = AHCI_CAP_NP(cap) + 1;

	mmio_write32(ctrl->mmio_base, AHCI_GHC,
		mmio_read32(ctrl->mmio_base, AHCI_GHC) | AHCI_GHC_AE);
	wmb();

	int found = 0;
	for(int port = 0; port < nr_ports; port++) {
		if(!(pi & (1u << port))) continue;
		int ret = ahci_probe_port(ctrl, port);
		if(ret > 0) found++;
	}

	printk("ahci: %d ATA device(s) found\n", found);
	return 1;
}

static pci_device_id_t ahci_ids[] = {
	{ 0, 0, 0, 0, 0x010601, 0xffffff},
	{},
};

BUILTIN_DRIVER(ahci, {
	.name = "ahci",
	.bus_name = "pci",
	.id_table = ahci_ids,
	.probe = ahci_probe,
});
