#include <kernel/driver.h>
#include <drv/ahci.h>
#include <kernel/log.h>
#include <kernel/io.h>
#include <kernel/clocksource.h>
#include <kernel/paging.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif

#include <acpi/acpi.h>

#include <drv/pci.h>

#include <mm/kmalloc.h>
#include <mm/vmem.h>

#include <utils/memutils.h>
#include <utils/boot_cmdline.h>

#include <kernel/meta.h>
#include <utils/debug.h>

static slub_cache_t *ahci_cache_256;
static slub_cache_t *ahci_cache_512;
static slub_cache_t *ahci_cache_1024;

#ifdef QEMU_INTEGRATION_TEST
static bool ahci_test_injected(uint32_t point) {
	return (QEMU_TEST_INJECT_MASK & point) != 0;
}
#endif

static bool ensure_slub_caches(void) {
	/* DMA32 caches are valid for both 32-bit-only and 64-bit-capable HBAs. */
	if(!ahci_cache_256)
		ahci_cache_256  = kmalloc_get_cache(256,  SLUB_DMA32);
	if(!ahci_cache_512)
		ahci_cache_512  = kmalloc_get_cache(512,  SLUB_DMA32);
	if(!ahci_cache_1024)
		ahci_cache_1024 = kmalloc_get_cache(1024, SLUB_DMA32);
	return ahci_cache_256 && ahci_cache_512 && ahci_cache_1024;
}

static bool ahci_dma_address_valid(ahci_ctrl_t *ctrl, uintptr_t paddr,
		size_t size) {
	if(size == 0 || paddr > UINTPTR_MAX - (size - 1)) return false;
	if(ctrl->supports_64bit_dma) return true;
	return paddr + size - 1 < ZONE_DMA32_LIMIT;
}

static int ahci_bios_handoff(uintptr_t abar) {
	if(!(mmio_read32(abar, AHCI_CAP2) & AHCI_CAP2_BOH)) return 0;
	mmio_write32(abar, AHCI_BOHC,
		mmio_read32(abar, AHCI_BOHC) | AHCI_BOHC_OOS);
	wmb();
	uint64_t start = clocksource_ns();
	while(mmio_read32(abar, AHCI_BOHC) & (AHCI_BOHC_BOS | AHCI_BOHC_BB)) {
		if(clocksource_ns() - start >= TIME_1S * 2)
			return -ETIMEDOUT;
		asm volatile("pause");
	}
	return 0;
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
			return -ETIMEDOUT;
	}
	return 0;
}

static void port_stop(uintptr_t abar, int port) {
	uint32_t cmd = port_read(abar, port, AHCI_PxCMD);
	cmd &= ~(AHCI_PxCMD_ST | AHCI_PxCMD_FRE);
	port_write(abar, port, AHCI_PxCMD, cmd);
}

static bool port_release_dma_buffers(ahci_ctrl_t *ctrl, int port) {
	ahci_port_data_t *port_data = &ctrl->port_data[port];
	if(!port_data->cl_paddr && !port_data->rx_fis_paddr
			&& !port_data->cmd_table_paddr && !port_data->identify_paddr)
		return true;

	port_stop(ctrl->mmio_base, port);
	port_write(ctrl->mmio_base, port, AHCI_PxIE, 0);
#ifdef QEMU_INTEGRATION_TEST
	uint32_t signature = port_read(ctrl->mmio_base, port, AHCI_PxSIG);
	if(ahci_test_injected(TEST_INJECT_AHCI_SKIP_QUIESCE_FAILURE)
			&& (signature == 0xeb140101 || signature == 0x96690101)) {
		printk("ahci-test: injecting persistent skipped-device quiesce failure\n");
		return false;
	}
#endif
	if(port_poll_clear(ctrl->mmio_base, port, AHCI_PxCMD,
			AHCI_PxCMD_CR | AHCI_PxCMD_FR, TIME_1MS * 100)) {
		printk("ahci: port %d: DMA engine did not quiesce; retaining buffers\n",
			port);
		return false;
	}

	port_write(ctrl->mmio_base, port, AHCI_PxCLB, 0);
	port_write(ctrl->mmio_base, port, AHCI_PxCLBU, 0);
	port_write(ctrl->mmio_base, port, AHCI_PxFB, 0);
	port_write(ctrl->mmio_base, port, AHCI_PxFBU, 0);
	port_write(ctrl->mmio_base, port, AHCI_PxIS, 0xffffffff);
	if(port_data->cl_paddr)
		memset((void *)vmem_higher_half(port_data->cl_paddr), 0,
			AHCI_CMDLIST_MEM_SIZE);
	wmb();

	if(port_data->cmd_table_paddr)
		slub_free((void *)vmem_higher_half(port_data->cmd_table_paddr));
	if(port_data->identify_paddr)
		slub_free((void *)vmem_higher_half(port_data->identify_paddr));
	if(port_data->cl_paddr)
		slub_free((void *)vmem_higher_half(port_data->cl_paddr));
	if(port_data->rx_fis_paddr)
		slub_free((void *)vmem_higher_half(port_data->rx_fis_paddr));
	port_data->cl_paddr = 0;
	port_data->rx_fis_paddr = 0;
	port_data->cmd_table_paddr = 0;
	port_data->identify_paddr = 0;
	return true;
}

#ifdef QEMU_INTEGRATION_TEST
static int ahci_test_inject_cmd_table_alloc_failure(ahci_ctrl_t *ctrl,
		int port) {
	if(!ahci_test_injected(TEST_INJECT_AHCI_CMD_TABLE_ALLOC)) return 0;
	printk("ahci-test: injecting command-table allocation failure\n");
	return port_release_dma_buffers(ctrl, port) ? -ENOMEM : -ETIMEDOUT;
}

static int ahci_test_inject_identify_alloc_failure(ahci_ctrl_t *ctrl,
		int port, ahci_cmd_table_t *cmd_table) {
	if(!ahci_test_injected(TEST_INJECT_AHCI_IDENTIFY_ALLOC)) return 0;
	printk("ahci-test: injecting IDENTIFY allocation failure\n");
	slub_free(cmd_table);
	return port_release_dma_buffers(ctrl, port) ? -ENOMEM : -ETIMEDOUT;
}

static int ahci_test_inject_post_submit_timeout(ahci_ctrl_t *ctrl, int port) {
	if(!ahci_test_injected(TEST_INJECT_AHCI_POST_SUBMIT_TIMEOUT)) return 0;
	printk("ahci-test: injecting timeout after PxCI publish\n");
	port_release_dma_buffers(ctrl, port);
	return -ETIMEDOUT;
}

#endif

static int port_poll_set(uintptr_t abar, int port, uint32_t reg,
	uint32_t mask, uint64_t timeout_ns) {
	uint64_t start = clocksource_ns();
	while(!(port_read(abar, port, reg) & mask)) {
		if(clocksource_ns() - start > timeout_ns)
			return -ETIMEDOUT;
	}
	return 0;
}

#define AHCI_IDENTIFY_CAP_LBA BIT(9)
#define AHCI_IDENTIFY_CMDSET_W1_LBA48 BIT(10)
#define AHCI_IDENTIFY_FIELD_VALID_MASK (BIT(15) | BIT(14))
#define AHCI_IDENTIFY_FIELD_VALID_VALUE BIT(14)
#define AHCI_IDENTIFY_LOGICAL_SECTOR_LONGER BIT(12)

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
	uint16_t sector_size_desc;
	uint16_t unused107[10];
	uint32_t words_per_logical_sector;
	uint16_t unused119[136];
	uint16_t integrity_crc;
} ahci_identify_packet_t;

static_assert(sizeof(ahci_identify_packet_t) == 512);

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

static bool ahci_calculate_capacity(const ahci_identify_packet_t *packet,
	uint64_t *out_capacity) {
	if(!packet || !out_capacity) return false;
	*out_capacity = 0;
	uint64_t sector_size = 512;
	uint64_t nr_sector = 0;

	uint16_t sector_desc = packet->sector_size_desc;
	if((sector_desc & AHCI_IDENTIFY_FIELD_VALID_MASK)
			== AHCI_IDENTIFY_FIELD_VALID_VALUE
			&& (sector_desc & AHCI_IDENTIFY_LOGICAL_SECTOR_LONGER)) {
		uint32_t words = packet->words_per_logical_sector;
		if(words < 256) return false;
		sector_size = (uint64_t)words * sizeof(uint16_t);
	}

	uint16_t command_set = packet->command_set_support[1];
	if((command_set & AHCI_IDENTIFY_FIELD_VALID_MASK)
			== AHCI_IDENTIFY_FIELD_VALID_VALUE
			&& (command_set & AHCI_IDENTIFY_CMDSET_W1_LBA48)) {
		nr_sector = packet->lba48_sectors;
	} else if (packet->capabilities & AHCI_IDENTIFY_CAP_LBA) {
		nr_sector = packet->lba_sectors;
	} else {
		nr_sector = (uint64_t)packet->chs_cylinders
			* packet->chs_heads * packet->chs_sectors_per_track;
	}

	if(nr_sector == 0 || nr_sector > UINT64_MAX / sector_size) return false;
	*out_capacity = sector_size * nr_sector;
	return true;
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

	uint64_t capacity;
	if(ahci_calculate_capacity(packet, &capacity))
		printk("ahci: capacity %lu bytes(%.02fmb)\n",
			capacity, (double)capacity / MEM_1M);
	else
		printk("ahci: capacity unavailable (invalid IDENTIFY geometry)\n");
}

static int ahci_probe_port(ahci_ctrl_t *ctrl, int port) {
	uintptr_t abar = ctrl->mmio_base;
	ahci_port_data_t *port_data = &ctrl->port_data[port];

	uint32_t ssts = port_read(abar, port, AHCI_PxSSTS);
	if((ssts & AHCI_PxSSTS_DET_MASK) != AHCI_PxSSTS_DET_PHY_READY)
		return 0;

	printk("ahci: port %d: PHY ready\n", port);

	if(!ensure_slub_caches()) return -ENOMEM;

	port_stop(abar, port);
	port_write(abar, port, AHCI_PxSERR, 0xffffffff);
	if(port_poll_clear(abar, port, AHCI_PxCMD,
		AHCI_PxCMD_CR | AHCI_PxCMD_FR, TIME_1MS * 100))
		return -ETIMEDOUT;

	void *cl_buffer = slub_allocate(ahci_cache_1024);
	if(!cl_buffer) return -ENOMEM;
	void *rx_fis_buffer = slub_allocate(ahci_cache_256);
	if(!rx_fis_buffer) {
		slub_free(cl_buffer);
		return -ENOMEM;
	}
	uintptr_t cl_paddr = vmem_strip_mask(cl_buffer);
	uintptr_t rx_fis_paddr = vmem_strip_mask(rx_fis_buffer);
	if(!ahci_dma_address_valid(ctrl, cl_paddr,
			AHCI_CMDLIST_MEM_SIZE)
			|| !ahci_dma_address_valid(ctrl, rx_fis_paddr,
				AHCI_RxFIS_MEM_SIZE)
			|| cl_paddr > UINT32_MAX || rx_fis_paddr > UINT32_MAX) {
		slub_free(rx_fis_buffer);
		slub_free(cl_buffer);
		return -EFAULT;
	}
	port_data->cl_paddr = cl_paddr;
	port_data->rx_fis_paddr = rx_fis_paddr;

	memset((void*)vmem_higher_half(port_data->cl_paddr), 0, AHCI_CMDLIST_MEM_SIZE);
	memset((void*)vmem_higher_half(port_data->rx_fis_paddr), 0, AHCI_RxFIS_MEM_SIZE);

	port_write(abar, port, AHCI_PxCLB,  (uint32_t)(port_data->cl_paddr));
	port_write(abar, port, AHCI_PxCLBU, 0);
	port_write(abar, port, AHCI_PxFB,   (uint32_t)(port_data->rx_fis_paddr));
	port_write(abar, port, AHCI_PxFBU, 0);
	wmb();

	port_write(abar, port, AHCI_PxCMD,
		port_read(abar, port, AHCI_PxCMD) | AHCI_PxCMD_FRE);
	if(port_poll_set(abar, port, AHCI_PxCMD, AHCI_PxCMD_FR, TIME_1MS * 100)) {
		port_release_dma_buffers(ctrl, port);
		return -ETIMEDOUT;
	}

	port_write(abar, port, AHCI_PxCMD,
		port_read(abar, port, AHCI_PxCMD) | AHCI_PxCMD_ST);
	if(port_poll_set(abar, port, AHCI_PxCMD, AHCI_PxCMD_CR, TIME_1MS * 100)) {
		port_release_dma_buffers(ctrl, port);
		return -ETIMEDOUT;
	}

	uint32_t sig = port_read(abar, port, AHCI_PxSIG);
	if(sig == 0xeb140101) {
		printk("ahci: port %d: ATAPI, skipping\n", port);
		if(!port_release_dma_buffers(ctrl, port)) return -ETIMEDOUT;
		return 0;
	}
	if(sig == 0x96690101) {
		printk("ahci: port %d: PM, skipping\n", port);
		if(!port_release_dma_buffers(ctrl, port)) return -ETIMEDOUT;
		return 0;
	}

#ifdef QEMU_INTEGRATION_TEST
	int test_ret = ahci_test_inject_cmd_table_alloc_failure(ctrl, port);
	if(test_ret != 0) return test_ret;
#endif
	ahci_cmd_table_t *ct = slub_allocate(ahci_cache_256);
	if(!ct) {
		port_release_dma_buffers(ctrl, port);
		return -ENOMEM;
	}
	uintptr_t ct_paddr = vmem_strip_mask((uintptr_t)ct);
	if(!ahci_dma_address_valid(ctrl, ct_paddr, AHCI_CMDTABLE_MEM_SIZE)) {
		slub_free(ct);
		port_release_dma_buffers(ctrl, port);
		return -EFAULT;
	}
	memset(ct, 0, AHCI_CMDTABLE_MEM_SIZE);

#ifdef QEMU_INTEGRATION_TEST
	test_ret = ahci_test_inject_identify_alloc_failure(ctrl, port, ct);
	if(test_ret != 0) return test_ret;
#endif
	ahci_identify_packet_t *buf = slub_allocate(ahci_cache_512);
	if(!buf) {
		slub_free(ct);
		port_release_dma_buffers(ctrl, port);
		return -ENOMEM;
	}
	uintptr_t buf_paddr = vmem_strip_mask((uintptr_t)buf);
	if(!ahci_dma_address_valid(ctrl, buf_paddr,
			sizeof(ahci_identify_packet_t))
			|| ct_paddr > UINT32_MAX || buf_paddr > UINT32_MAX) {
		slub_free(buf);
		slub_free(ct);
		port_release_dma_buffers(ctrl, port);
		return -EFAULT;
	}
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

	/*
	 * From this point the HBA may dereference both allocations.  Publish
	 * ownership in persistent port state before publishing the command.
	 */
	port_data->cmd_table_paddr = ct_paddr;
	port_data->identify_paddr = buf_paddr;
	wmb();
	port_write(abar, port, AHCI_PxCI, 1);
#ifdef QEMU_INTEGRATION_TEST
	test_ret = ahci_test_inject_post_submit_timeout(ctrl, port);
	if(test_ret != 0) return test_ret;
#endif

	if(port_poll_clear(abar, port, AHCI_PxCI, 1, TIME_1MS * 100)) {
		printk("ahci: port %d: IDENTIFY timeout\n", port);
		uint32_t serr = port_read(abar, port, AHCI_PxSERR);
		port_write(abar, port, AHCI_PxSERR, serr);
		if(!port_release_dma_buffers(ctrl, port)) {
			printk("ahci: port %d: retaining in-flight IDENTIFY buffers\n", port);
		}
		return -ETIMEDOUT;
	}

	uint32_t tfd = port_read(abar, port, AHCI_PxTFD);
	if(tfd & (AHCI_PxTFD_ERR | AHCI_PxTFD_BSY)) {
		if(!port_release_dma_buffers(ctrl, port)) {
			printk("ahci: port %d: retaining in-flight IDENTIFY buffers\n", port);
		}
		return -EIO;
	}

	mb();

	printk("ahci: port %d: IDENTIFY OK\n", port);
	identify_dump(buf);

	/* Diagnostic-only probe: never leave a DMA engine or backing alive. */
	if(!port_release_dma_buffers(ctrl, port))
		return -ETIMEDOUT;

	return 1;
}

static int ahci_probe(device_t *dev) {
	pci_device_t *pci_dev = container_of(dev, pci_device_t, meta);
	pci_bar_info_t abar;
	if(!pci_device_probe_bar_info(pci_dev, 5, &abar)
			|| (abar.flags & PCI_BAR_INFO_IO) || abar.addr == 0) {
		printk("ahci: controller has no usable MMIO BAR5\n");
		return -ENODEV;
	}
	if(abar.size < AHCI_BOHC + sizeof(uint32_t)
			|| !paging_physical_range_in_direct_map_window(abar.addr,
				AHCI_BOHC + sizeof(uint32_t))) {
		printk("ahci: BAR5 is too small or outside the direct map\n");
		return -EINVAL;
	}

	uint16_t original_command = pci_read_config_segment(pci_dev->segment,
		pci_dev->bus, pci_dev->dev, pci_dev->func, PCI_CONFIG_COMMAND, 2);
	uint16_t enabled_command = original_command | PCI_COMMAND_MEMORY_SPACE
		| PCI_COMMAND_BUS_MASTER;
	pci_write_config_segment(pci_dev->segment, pci_dev->bus, pci_dev->dev,
		pci_dev->func, PCI_CONFIG_COMMAND, enabled_command, 2);
	uintptr_t abar_vaddr;
	int map_ret = paging_direct_map_set_uc(abar.addr,
		AHCI_BOHC + sizeof(uint32_t), &abar_vaddr);
	if(map_ret != 0) {
		pci_write_config_segment(pci_dev->segment, pci_dev->bus, pci_dev->dev,
			pci_dev->func, PCI_CONFIG_COMMAND, original_command, 2);
		return map_ret;
	}
	if(ahci_bios_handoff(abar_vaddr) != 0) {
		printk("ahci: BIOS ownership handoff timed out\n");
		pci_write_config_segment(pci_dev->segment, pci_dev->bus, pci_dev->dev,
			pci_dev->func, PCI_CONFIG_COMMAND, original_command, 2);
		return -ETIMEDOUT;
	}

	ahci_ctrl_t *ctrl = kmalloc(sizeof(ahci_ctrl_t), 0);
	if(!ctrl) {
		printk("ahci: OOM allocating controller state\n");
		pci_write_config_segment(pci_dev->segment, pci_dev->bus, pci_dev->dev,
			pci_dev->func, PCI_CONFIG_COMMAND, original_command, 2);
		return -ENOMEM;
	}
	memset(ctrl, 0, sizeof(*ctrl));
	ctrl->mmio_base = abar_vaddr;
	ctrl->quirks = 0;

	dev->driver_data = ctrl;

	printk("ahci: mmio_base at 0x%lx\n", ctrl->mmio_base);

	uint32_t cap = mmio_read32(ctrl->mmio_base, AHCI_CAP);
	uint32_t pi  = mmio_read32(ctrl->mmio_base, AHCI_PI);
	ctrl->supports_64bit_dma = AHCI_CAP_S64A(cap) != 0;
	printk("ahci: DMA addressing=%s\n",
		ctrl->supports_64bit_dma ? "64-bit" : "32-bit (DMA32 buffers)");

	int nr_ports = AHCI_CAP_NP(cap) + 1;
	size_t required_bar_size = AHCI_PORT_OFF(nr_ports - 1)
		+ AHCI_PxCI + sizeof(uint32_t);
	if(abar.size < required_bar_size
			|| !paging_physical_range_in_direct_map_window(
				abar.addr, required_bar_size)) {
		printk("ahci: BAR5 size 0x%lx cannot cover %d advertised ports\n",
			abar.size, nr_ports);
		dev->driver_data = NULL;
		kfree(ctrl);
		pci_write_config_segment(pci_dev->segment, pci_dev->bus, pci_dev->dev,
			pci_dev->func, PCI_CONFIG_COMMAND, original_command, 2);
		return -EINVAL;
	}
	map_ret = paging_direct_map_set_uc(abar.addr, required_bar_size,
		&ctrl->mmio_base);
	if(map_ret != 0) {
		dev->driver_data = NULL;
		kfree(ctrl);
		pci_write_config_segment(pci_dev->segment, pci_dev->bus, pci_dev->dev,
			pci_dev->func, PCI_CONFIG_COMMAND, original_command, 2);
		return map_ret;
	}

	uint32_t original_ghc = mmio_read32(ctrl->mmio_base, AHCI_GHC);
	mmio_write32(ctrl->mmio_base, AHCI_GHC,
		(original_ghc | AHCI_GHC_AE) & ~AHCI_GHC_IE);
	mmio_write32(ctrl->mmio_base, AHCI_IS, 0xffffffff);
	wmb();

	int found = 0;
	int probe_error = 0;
	for(int port = 0; port < nr_ports; port++) {
		if(!(pi & (1u << port))) continue;
		int ret = ahci_probe_port(ctrl, port);
		if(ret > 0) found++;
		else if(ret < 0) {
			printk("ahci: port %d probe failed: %d\n", port, ret);
			probe_error = ret;
			break;
		}
	}
	if(probe_error) {
		bool released = true;
		for(int port = 0; port < nr_ports; port++)
			if(!port_release_dma_buffers(ctrl, port)) released = false;
		if(!released)
			panic("ahci: rollback could not quiesce DMA on %s", dev->name);
	}

	printk("ahci: %d ATA device(s) found\n", found);
	/*
	 * AHCI is intentionally a boot-time diagnostic, not a published block
	 * driver.  Restore the firmware-visible enable state and PCI command,
	 * release all software state, and leave the device unbound.
	 */
	/* Ownership was handed to the OS; never republish an unowned IRQ source. */
	mmio_write32(ctrl->mmio_base, AHCI_IS, 0xffffffff);
	mmio_write32(ctrl->mmio_base, AHCI_GHC, original_ghc & ~AHCI_GHC_IE);
	wmb();
	uint32_t final_ghc = mmio_read32(ctrl->mmio_base, AHCI_GHC);
	dev->driver_data = NULL;
	kfree(ctrl);
	pci_write_config_segment(pci_dev->segment, pci_dev->bus, pci_dev->dev,
		pci_dev->func, PCI_CONFIG_COMMAND, original_command, 2);
	uint16_t final_command = pci_read_config_segment(pci_dev->segment,
		pci_dev->bus, pci_dev->dev, pci_dev->func, PCI_CONFIG_COMMAND, 2);
	if(final_command != original_command
			|| final_ghc != (original_ghc & ~AHCI_GHC_IE))
		panic("ahci: teardown state restore failed");
	printk("ahci: teardown complete, PCI command/GHC restored, DMA released\n");
	return probe_error;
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
