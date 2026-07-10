#include <drv/pci.h>

#include <mm/kmalloc.h>
#include <mm/resource.h>

#include <utils/debug.h>
#include <utils/string.h>

#include <third-party/nanoprintf.h>

static pci_device_t *pci_new_device(void) {
	static slub_cache_t *cache = NULL;

	if (!cache) {
		cache = kmalloc_get_cache(sizeof(pci_device_t), 0);
	}

	return slub_allocate(cache);
}

static int pci_id_match(pci_device_id_t *id, pci_device_t *dev) {
	if(id->vendor && id->vendor != dev->vendor_id)
		return 0;
	if(id->device && id->device != dev->device_id)
		return 0;
	uint32_t dev_class = (uint32_t)dev->class_code
		| ((uint32_t)dev->subclass << 8)
		| ((uint32_t)dev->prog_if << 16);
	if((dev_class ^ id->class) & id->class_mask)
		return 0;
	return 1;
}

uintptr_t pci_device_get_bar(pci_device_t *dev, uint8_t idx) {
	if(idx >= 6) return 0;

	uint32_t bar = dev->bars[idx];
	if(bar == 0xffffffff || bar == 0) return 0;

	if(PCI_BAR_IS_IO(bar)) {
		return bar;
	} else {
		if(!PCI_BAR_MMIO_IS_64BIT(bar)) {
			return bar;
		} else {
			if(idx + 1 >= 6) {
				return 0;
			}

			return (((uint64_t)dev->bars[idx + 1]) << 32) | bar;
		}
	}
}

bool pci_device_get_bar_info(pci_device_t *dev, uint8_t idx, pci_bar_info_t *out) {
	if (idx >= 6) return false;

	uint32_t bar_orig = dev->bars[idx];
	if (bar_orig == 0 || bar_orig == 0xffffffff) return false;

	uint8_t bus = dev->bus;
	uint8_t dev_nr = dev->dev;
	uint8_t func = dev->func;

	bool is_io = PCI_BAR_IS_IO(bar_orig);
	if (is_io) out->flags = PCI_BAR_INFO_IO;

	if (!is_io && PCI_BAR_MMIO_IS_64BIT(bar_orig)) {
		if (idx + 1 >= 6) return false;

		uint32_t bar_hi_orig = dev->bars[idx + 1];
		out->addr = PCI_BAR_MMIO_ADDRESS(((uintptr_t)bar_hi_orig << 32) | bar_orig);

		pci_write_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + idx * 4, 0xffffffff, 4);
		pci_write_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + (idx + 1) * 4, 0xffffffff, 4);
		
		uintptr_t size_lo = pci_read_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + idx * 4, 4);
		uintptr_t size_hi = pci_read_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + (idx + 1) * 4, 4);
		size_hi <<= 32;
		
		pci_write_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + idx * 4, bar_orig, 4);
		pci_write_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + (idx + 1) * 4, bar_hi_orig, 4);

		out->size = ~PCI_BAR_MMIO_ADDRESS(size_hi | size_lo) + 1;
		out->flags |= PCI_BAR_INFO_64BITS_MMIO;
	} else {
		out->addr = is_io ? PCI_BAR_IO_ADDRESS(bar_orig) : PCI_BAR_MMIO_ADDRESS(bar_orig);

		pci_write_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + idx * 4, 0xffffffff, 4);
		uint32_t size = pci_read_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + idx * 4, 4);
		pci_write_config(bus, dev_nr, func, PCI_CONFIG_BAR0 + idx * 4, bar_orig, 4);

		out->size = ~(is_io ? PCI_BAR_IO_ADDRESS(size) : PCI_BAR_MMIO_ADDRESS(size)) + 1;
	}

	return true;
}

static int pci_match_driver(device_t *dev, driver_t *drv) {
	pci_device_t *pci_dev = container_of(dev, pci_device_t, meta);

	for(pci_device_id_t *id = drv->id_table;
		id->vendor || id->device || id->class; id++) {
		if(pci_id_match(id, pci_dev)) {
			return drv->probe(dev) == 1;
		}
	}

	return 0;
}

bus_t g_pci_bus = {
	.name = "pci",
	.match = pci_match_driver
};

int pci_enumerate_bus(device_t *parent, uint8_t bus) {
	int nr_devices = 0;
	for(int dev = 0; dev < 32; dev++) {
		for(int func = 0; func < 8; func++) {
			uint16_t vendor = pci_read_config(bus, dev, func, PCI_CONFIG_VENDOR, 2);
			if(vendor == 0xffff) continue;

			++nr_devices;

			pci_device_t *pci_dev = pci_new_device();
			pci_dev->bus = bus;
			pci_dev->dev = dev;
			pci_dev->func = func;

			pci_dev->vendor_id = vendor;
			pci_dev->device_id =
					pci_read_config(bus, dev, func, PCI_CONFIG_DEVICE, 2);
			pci_dev->revision =
					pci_read_config(bus, dev, func, PCI_CONFIG_REVISION, 1);
			pci_dev->prog_if = pci_read_config(bus, dev, func, PCI_CONFIG_PROG_IF, 1);
			pci_dev->class_code =
					pci_read_config(bus, dev, func, PCI_CONFIG_CLASS, 1);
			pci_dev->subclass =
					pci_read_config(bus, dev, func, PCI_CONFIG_SUBCLASS, 1);
			pci_dev->header_type =
					pci_read_config(bus, dev, func, PCI_CONFIG_HEADER_TYPE, 1);

			for(int i = 0; i < 6; i++) {
				pci_dev->bars[i] =
						pci_read_config(bus, dev, func, PCI_CONFIG_BAR0 + i * 4, 4);
			}

			pci_dev->irq_line =
					pci_read_config(bus, dev, func, PCI_CONFIG_INTR_LINE, 1);
			pci_dev->irq_pin =
					pci_read_config(bus, dev, func, PCI_CONFIG_INTR_PIN, 1);

			char buf[sizeof("pci:DDDD:bb:dd.f")];
			npf_snprintf(buf, sizeof(buf), "pci:%04x:%02x:%02x.%d", 0, bus, dev, func);
			device_init(&pci_dev->meta, buf, &g_pci_bus);
			pci_dev->meta.parent = parent;

			struct {
				uintptr_t addr;
				uintptr_t size;
				resource_type_t type;
			} bars_decoded[6];
			int nr_bars = 0;

			for (int i = 0; i < 6; i++) {
				pci_bar_info_t info;
				if (!pci_device_get_bar_info(pci_dev, i, &info))
					continue;

				bars_decoded[nr_bars].addr = info.addr;
				bars_decoded[nr_bars].size = info.size;
				bars_decoded[nr_bars].type = (info.flags & PCI_BAR_INFO_IO) ? RESOURCE_IO : RESOURCE_MEM;
				++nr_bars;
			}

			if (nr_bars > 0) {
				pci_dev->meta.resources = kmalloc(nr_bars * sizeof(resource_t), 0);
				pci_dev->meta.nr_resources = nr_bars;

				for (int i = 0; i < nr_bars; i++) {
					resource_t *r = &pci_dev->meta.resources[i];
					r->type = bars_decoded[i].type;
					r->start = bars_decoded[i].addr;
					r->end = bars_decoded[i].addr + bars_decoded[i].size - 1;
				}
			}

			pci_dev->meta.irq = pci_dev->irq_line;
			
			list_append(&g_pci_bus.devices, &pci_dev->meta.bus_node);
			list_append(&parent->children, &pci_dev->meta.sibling);

			if(PCI_HEADER_TYPE(pci_dev->header_type) == PCI_HEADER_TYPE_BRIDGE) {
				uint8_t secondary_bus = pci_read_config(bus, dev, func, PCI_CONFIG_SEC_BUS, 1);

				if (secondary_bus == bus) {
					debug_msg("pci: Bus %d bridge points to itself, skipping", bus);
				} else {
					nr_devices += pci_enumerate_bus(&pci_dev->meta, secondary_bus);
				}
			}

			if(func == 0 && !PCI_HEADER_TYPE_IS_MULTIFN(pci_dev->header_type))
				break;
		}
	}
	return nr_devices;
}

void pci_init(void) {
	list_init(&g_pci_bus.devices);
	list_init(&g_pci_bus.drivers);

	pci_do_arch_init();
}

pci_device_t *pci_find_device(uint8_t bus, uint8_t dev, uint8_t func) {
	list_node_t *pos;
	list_for_each(pos, &g_pci_bus.devices) {
		pci_device_t *pci_dev = container_of(pos, pci_device_t, meta.bus_node);
		if (pci_dev->bus == bus && pci_dev->dev == dev && pci_dev->func == func)
			return pci_dev;
	}
	return NULL;
}

void pci_print_device(pci_device_t *dev) {
	printk("pci: %02x:%02x.%x %04x:%04x (class %02x%02x, prog-if %02x)\n",
								dev->bus,
								dev->dev,
								dev->func,
								dev->vendor_id,
								dev->device_id,
								dev->class_code,
								dev->subclass,
								dev->prog_if);
}
