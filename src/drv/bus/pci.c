#include <drv/pci.h>

#include <mm/kmalloc.h>
#include <kernel/device_resource.h>

#include <utils/debug.h>
#include <utils/memutils.h>
#include <utils/string.h>

#include <third-party/nanoprintf.h>

#ifdef ZERO_HOST_TEST
static const pci_probe_test_backend_t *pci_probe_test_backend;

void pci_probe_set_test_backend(const pci_probe_test_backend_t *backend) {
	pci_probe_test_backend = backend;
}
#endif

bool pci_requester_id_checked(uint8_t bus, uint8_t dev, uint8_t func,
		uint16_t *out_requester_id) {
	if(!out_requester_id || dev > 31 || func > 7) return false;
	*out_requester_id = ((uint16_t)bus << 8) | ((uint16_t)dev << 3) | func;
	return true;
}

static uint32_t pci_probe_read_config(pci_device_t *dev, uint16_t offset,
		int width) {
#ifdef ZERO_HOST_TEST
	if(pci_probe_test_backend && pci_probe_test_backend->read)
		return pci_probe_test_backend->read(dev->segment, dev->bus, dev->dev,
			dev->func, offset, width);
#endif
	return pci_read_config_segment(dev->segment, dev->bus, dev->dev,
		dev->func, offset, width);
}

static void pci_probe_write_config(pci_device_t *dev, uint16_t offset,
		uint32_t value, int width) {
#ifdef ZERO_HOST_TEST
	if(pci_probe_test_backend && pci_probe_test_backend->write) {
		pci_probe_test_backend->write(dev->segment, dev->bus, dev->dev,
			dev->func, offset, value, width);
		return;
	}
#endif
	pci_write_config_segment(dev->segment, dev->bus, dev->dev, dev->func,
		offset, value, width);
}

static pci_device_t *pci_new_device(void) {
	static slub_cache_t *cache = NULL;

	if (!cache) {
		cache = kmalloc_get_cache(sizeof(pci_device_t), 0);
	}

	return cache ? slub_allocate(cache) : NULL;
}

static int pci_topology_find_exact(const pci_topology_view_t *view,
		uint16_t segment, uint8_t bus, uint8_t dev, uint8_t func,
		const pci_device_t **out) {
	const pci_device_t *match = NULL;
	for(size_t i = 0; i < view->count; i++) {
		const pci_device_t *candidate = view->devices[i];
		if(!candidate || candidate->segment != segment || candidate->bus != bus
				|| candidate->dev != dev || candidate->func != func)
			continue;
		if(match) return -EEXIST;
		match = candidate;
	}
	if(!match) return -ENODEV;
	*out = match;
	return 0;
}

int pci_topology_validate(const pci_topology_view_t *view) {
	if(!view || view->count > PCI_TOPOLOGY_MAX_DEVICES) return -EINVAL;
	for(size_t i = 0; i < view->count; i++) {
		const pci_device_t *device = view->devices[i];
		if(!device || device->dev > 31 || device->func > 7) return -EINVAL;
		for(size_t j = 0; j < i; j++) {
			const pci_device_t *other = view->devices[j];
			if(other->segment == device->segment && other->bus == device->bus
					&& other->dev == device->dev && other->func == device->func)
				return -EEXIST;
		}
	}
	return 0;
}

int pci_topology_snapshot(pci_topology_view_t *view) {
	if(!view) return -EINVAL;
	memset(view, 0, sizeof(*view));
	list_node_t *node;
	list_for_each(node, &g_pci_bus.devices) {
		if(view->count == PCI_TOPOLOGY_MAX_DEVICES) return -EOVERFLOW;
		view->devices[view->count++] = container_of(node, pci_device_t,
			meta.bus_node);
	}
	return pci_topology_validate(view);
}

int pci_topology_resolve_path(const pci_topology_view_t *view,
		uint16_t segment, uint8_t start_bus,
		const pci_topology_path_element_t *path, size_t path_count,
		bool bridge_target, const pci_device_t **out_device) {
	if(!view || !path || !out_device || path_count == 0
			|| path_count > PCI_TOPOLOGY_MAX_PATH)
		return -EINVAL;
	int ret = pci_topology_validate(view);
	if(ret != 0) return ret;

	uint8_t bus = start_bus;
	const pci_device_t *device = NULL;
	for(size_t i = 0; i < path_count; i++) {
		ret = pci_topology_find_exact(view, segment, bus, path[i].device,
			path[i].function, &device);
		if(ret != 0) return ret;
		if(i + 1 == path_count) break;
		if(PCI_HEADER_TYPE(device->header_type) != PCI_HEADER_TYPE_BRIDGE
				|| !device->bridge_bus_valid
				|| device->bridge_primary_bus != bus
				|| device->bridge_secondary_bus <= bus
				|| device->bridge_secondary_bus
					> device->bridge_subordinate_bus)
			return -ENODEV;
		bus = device->bridge_secondary_bus;
	}
	if((PCI_HEADER_TYPE(device->header_type) == PCI_HEADER_TYPE_BRIDGE)
			!= bridge_target)
		return -ENODEV;
	*out_device = device;
	return 0;
}

bool pci_topology_has_sibling_function(const pci_topology_view_t *view,
		const pci_device_t *target) {
	if(!view || !target) return true;
	for(size_t i = 0; i < view->count; i++) {
		const pci_device_t *candidate = view->devices[i];
		if(candidate && candidate != target
				&& candidate->segment == target->segment
				&& candidate->bus == target->bus
				&& candidate->dev == target->dev)
			return true;
	}
	return false;
}

bool pci_topology_is_descendant(const pci_device_t *target,
		const pci_device_t *bridge) {
	if(!target || !bridge || target == bridge) return false;
	const device_t *parent = target->meta.parent;
	for(size_t depth = 0; parent && depth < 256; depth++) {
		if(parent == &bridge->meta) return true;
		parent = parent->parent;
	}
	return false;
}

static void pci_dump_device_details(const device_t *dev) {
	const pci_device_t *pci = container_of(dev, pci_device_t, meta);
	printk(" %04x:%02x:%02x.%x %04x:%04x", pci->segment, pci->bus,
		pci->dev, pci->func, pci->vendor_id, pci->device_id);
	if(PCI_HEADER_TYPE(pci->header_type) == PCI_HEADER_TYPE_BRIDGE)
		printk(" BRIDGE");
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

static uint8_t pci_device_bar_count(const pci_device_t *dev) {
	switch(PCI_HEADER_TYPE(dev->header_type)) {
	case PCI_HEADER_TYPE_NORMAL: return 6;
	case PCI_HEADER_TYPE_BRIDGE: return 2;
	case PCI_HEADER_TYPE_CARDBUS: return 1;
	default: return 0;
	}
}

bool pci_device_bar_is_high_half(const pci_device_t *dev, uint8_t idx) {
	if(!dev) return false;
	uint8_t bar_count = pci_device_bar_count(dev);
	if(idx >= bar_count) return false;

	for(uint8_t slot = 0; slot < idx;) {
		uint32_t bar = dev->bars[slot];
		bool is_64bit_low = bar != 0 && bar != UINT32_MAX
			&& !PCI_BAR_IS_IO(bar) && PCI_BAR_MMIO_TYPE_VALID(bar)
			&& PCI_BAR_MMIO_IS_64BIT(bar) && slot + 1 < bar_count;
		if(is_64bit_low) {
			if(slot + 1 == idx) return true;
			slot += 2;
		} else {
			slot++;
		}
	}
	return false;
}

uintptr_t pci_device_get_bar(pci_device_t *dev, uint8_t idx) {
	if(!dev) return 0;
	uint8_t bar_count = pci_device_bar_count(dev);
	if(idx >= bar_count) return 0;
	if(pci_device_bar_is_high_half(dev, idx)) return 0;

	uint32_t bar = dev->bars[idx];
	if(bar == 0xffffffff || bar == 0) return 0;

	if(PCI_BAR_IS_IO(bar)) {
		return bar;
	} else {
		if(!PCI_BAR_MMIO_TYPE_VALID(bar)) return 0;
		if(!PCI_BAR_MMIO_IS_64BIT(bar)) {
			return bar;
		} else {
			if(idx + 1 >= bar_count) {
				return 0;
			}

			return (((uint64_t)dev->bars[idx + 1]) << 32) | bar;
		}
	}
}

static bool pci_device_size_bar_destructive(pci_device_t *dev, uint8_t idx,
	pci_bar_info_t *out) {
	if(!dev || !out) return false;
	uint8_t bar_count = pci_device_bar_count(dev);
	if(idx >= bar_count) return false;
	if(pci_device_bar_is_high_half(dev, idx)) return false;
	*out = (pci_bar_info_t){0};

	uint32_t bar_orig = dev->bars[idx];
	if (bar_orig == 0 || bar_orig == 0xffffffff) return false;
	if(!PCI_BAR_IS_IO(bar_orig) && !PCI_BAR_MMIO_TYPE_VALID(bar_orig))
		return false;

	uint16_t command = pci_probe_read_config(dev, PCI_CONFIG_COMMAND, 2);
	uint16_t sizing_command = command
		& ~(PCI_COMMAND_IO_SPACE | PCI_COMMAND_MEMORY_SPACE
			| PCI_COMMAND_BUS_MASTER);
	pci_probe_write_config(dev, PCI_CONFIG_COMMAND, sizing_command, 2);

	bool is_io = PCI_BAR_IS_IO(bar_orig);
	if (is_io) out->flags = PCI_BAR_INFO_IO;

	if (!is_io && PCI_BAR_MMIO_IS_64BIT(bar_orig)) {
		if (idx + 1 >= bar_count) {
			pci_probe_write_config(dev, PCI_CONFIG_COMMAND, command, 2);
			return false;
		}

		uint32_t bar_hi_orig = dev->bars[idx + 1];
		out->addr = PCI_BAR_MMIO_ADDRESS(((uintptr_t)bar_hi_orig << 32) | bar_orig);

		pci_probe_write_config(dev, PCI_CONFIG_BAR0 + idx * 4, 0xffffffff, 4);
		pci_probe_write_config(dev, PCI_CONFIG_BAR0 + (idx + 1) * 4,
			0xffffffff, 4);

		uint32_t size_lo_raw = pci_probe_read_config(dev,
			PCI_CONFIG_BAR0 + idx * 4, 4);
		uintptr_t size_lo = size_lo_raw;
		uintptr_t size_hi = pci_probe_read_config(dev,
			PCI_CONFIG_BAR0 + (idx + 1) * 4, 4);
		size_hi <<= 32;

		pci_probe_write_config(dev, PCI_CONFIG_BAR0 + idx * 4, bar_orig, 4);
		pci_probe_write_config(dev, PCI_CONFIG_BAR0 + (idx + 1) * 4,
			bar_hi_orig, 4);

		out->size = ~PCI_BAR_MMIO_ADDRESS(size_hi | size_lo) + 1;
		out->flags |= PCI_BAR_INFO_64BITS_MMIO;
		if((size_lo_raw & 0xfU) != (bar_orig & 0xfU)) out->size = 0;
	} else {
		out->addr = is_io ? PCI_BAR_IO_ADDRESS(bar_orig) : PCI_BAR_MMIO_ADDRESS(bar_orig);

		pci_probe_write_config(dev, PCI_CONFIG_BAR0 + idx * 4, 0xffffffff, 4);
		uint32_t size = pci_probe_read_config(dev,
			PCI_CONFIG_BAR0 + idx * 4, 4);
		pci_probe_write_config(dev, PCI_CONFIG_BAR0 + idx * 4, bar_orig, 4);

		/* 32-bit BAR mask 必须在 32-bit 宽度内取反。 */
		out->size = pci_bar_size_from_mask32(size, is_io);
		uint32_t attribute_mask = is_io ? 0x3U : 0xfU;
		if((size & attribute_mask) != (bar_orig & attribute_mask)) out->size = 0;
	}

	pci_probe_write_config(dev, PCI_CONFIG_COMMAND, command, 2);

	return out->size != 0 && !(out->size & (out->size - 1))
		&& !(out->addr & (out->size - 1));
}

bool pci_device_probe_bar_info(pci_device_t *dev, uint8_t idx,
	pci_bar_info_t *out) {
	if(!dev || !out || idx >= pci_device_bar_count(dev)
			|| pci_device_bar_is_high_half(dev, idx))
		return false;
	uint8_t bit = BIT(idx);
	if(dev->bar_probed_mask & bit) {
		if(!(dev->bar_valid_mask & bit)) return false;
		*out = dev->bar_info[idx];
		return true;
	}

	pci_bar_info_t info;
	bool valid = pci_device_size_bar_destructive(dev, idx, &info);
	dev->bar_probed_mask |= bit;
	if(valid) {
		dev->bar_info[idx] = info;
		dev->bar_valid_mask |= bit;
		if(info.flags & PCI_BAR_INFO_64BITS_MMIO)
			dev->bar_probed_mask |= BIT(idx + 1);
	}
	if(valid) *out = info;
	return valid;
}

static int pci_match_driver(device_t *dev, driver_t *drv) {
	pci_device_t *pci_dev = container_of(dev, pci_device_t, meta);

	for(pci_device_id_t *id = drv->id_table;
		id->vendor || id->device || id->class; id++) {
		if(pci_id_match(id, pci_dev)) {
			int ret = drv->probe(dev);
			return ret < 0 ? ret : ret == 1;
		}
	}

	return 0;
}

bus_t g_pci_bus = {
	.name = "pci",
	.match = pci_match_driver
};

struct pci_enumeration_context {
	bool visited[256];
};

static int pci_enumerate_bus_inner(device_t *parent, uint16_t segment,
		uint8_t bus, struct pci_enumeration_context *context) {
	if(!parent || !pci_config_available(segment, bus)) return -ENODEV;
	if(context->visited[bus]) {
		debug_msg("pci: segment %u bus %u is reachable more than once\n",
			segment, bus);
		return -ELOOP;
	}
	context->visited[bus] = true;

	int nr_devices = 0;
	for(int dev = 0; dev < 32; dev++) {
		for(int func = 0; func < 8; func++) {
			uint16_t vendor = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_VENDOR, 2);
			if(vendor == PCI_VENDOR_INVALID) continue;

			pci_device_t *pci_dev = pci_new_device();
			if(!pci_dev) return -ENOMEM;
			memset(pci_dev, 0, sizeof(*pci_dev));
			pci_dev->segment = segment;
			pci_dev->bus = bus;
			pci_dev->dev = dev;
			pci_dev->func = func;
			pci_dev->vendor_id = vendor;
			pci_dev->device_id = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_DEVICE, 2);
			pci_dev->revision = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_REVISION, 1);
			pci_dev->prog_if = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_PROG_IF, 1);
			pci_dev->class_code = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_CLASS, 1);
			pci_dev->subclass = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_SUBCLASS, 1);
			pci_dev->header_type = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_HEADER_TYPE, 1);
			if(pci_find_device(segment, bus, dev, func)) {
				slub_free(pci_dev);
				return -EEXIST;
			}

			uint8_t bar_count = pci_device_bar_count(pci_dev);
			for(uint8_t i = 0; i < bar_count; i++)
				pci_dev->bars[i] = pci_read_config_segment(segment, bus, dev, func,
					PCI_CONFIG_BAR0 + i * 4, 4);

			pci_dev->irq_line = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_INTR_LINE, 1);
			pci_dev->irq_pin = pci_read_config_segment(
				segment, bus, dev, func, PCI_CONFIG_INTR_PIN, 1);

			char buf[sizeof("pci:DDDD:bb:dd.f")];
			npf_snprintf(buf, sizeof(buf), "pci:%04x:%02x:%02x.%d",
				segment, bus, dev, func);
			if(device_init(&pci_dev->meta, buf, &g_pci_bus) != 0) {
				slub_free(pci_dev);
				return -ENOMEM;
			}
			pci_dev->meta.parent = parent;
			pci_dev->meta.dump_bus_details = pci_dump_device_details;

			struct {
				uintptr_t addr;
				uintptr_t size;
				resource_type_t type;
			} bars_decoded[6];
			int nr_bars = 0;

			for(uint8_t i = 0; i < bar_count; i++) {
				pci_bar_info_t info;
				if(!pci_device_probe_bar_info(pci_dev, i, &info)) continue;
				if(info.size == 0 || info.addr > UINTPTR_MAX - (info.size - 1))
					continue;

				bars_decoded[nr_bars].addr = info.addr;
				bars_decoded[nr_bars].size = info.size;
				bars_decoded[nr_bars].type =
					(info.flags & PCI_BAR_INFO_IO) ? RESOURCE_IO : RESOURCE_MEM;
				nr_bars++;
				if(info.flags & PCI_BAR_INFO_64BITS_MMIO) i++;
			}

			if(nr_bars > 0) {
				pci_dev->meta.resources = kmalloc(
					nr_bars * sizeof(resource_t), 0);
				if(!pci_dev->meta.resources) {
					device_deinit(&pci_dev->meta);
					slub_free(pci_dev);
					return -ENOMEM;
				}
				pci_dev->meta.nr_resources = nr_bars;

				for(int i = 0; i < nr_bars; i++) {
					resource_t *r = &pci_dev->meta.resources[i];
					r->type = bars_decoded[i].type;
					r->start = bars_decoded[i].addr;
					r->end = bars_decoded[i].addr + bars_decoded[i].size - 1;
				}
			}

			pci_dev->meta.irq = pci_dev->irq_line;
			pci_dev->meta.irq_valid = pci_dev->irq_pin != 0
				&& pci_dev->irq_line != 0xff;
			list_append(&g_pci_bus.devices, &pci_dev->meta.bus_node);
			list_append(&parent->children, &pci_dev->meta.sibling);
			nr_devices++;

			if(PCI_HEADER_TYPE(pci_dev->header_type) == PCI_HEADER_TYPE_BRIDGE) {
				uint8_t primary_bus = pci_read_config_segment(segment, bus, dev,
					func, PCI_CONFIG_PRIMARY_BUS, 1);
				uint8_t secondary_bus = pci_read_config_segment(segment, bus, dev,
					func, PCI_CONFIG_SEC_BUS, 1);
				uint8_t subordinate_bus = pci_read_config_segment(segment, bus, dev,
					func, PCI_CONFIG_SUBORDINATE_BUS, 1);
				if(primary_bus != bus || secondary_bus == bus
						|| secondary_bus > subordinate_bus) {
					debug_msg("pci: invalid bridge buses %u/%u/%u on %04x:%02x:%02x.%x\n",
						primary_bus, secondary_bus, subordinate_bus,
						segment, bus, dev, func);
					return -EINVAL;
				}
				pci_dev->bridge_primary_bus = primary_bus;
				pci_dev->bridge_secondary_bus = secondary_bus;
				pci_dev->bridge_subordinate_bus = subordinate_bus;
				pci_dev->bridge_bus_valid = true;
				int child_count = pci_enumerate_bus_inner(
					&pci_dev->meta, segment, secondary_bus, context);
				if(child_count < 0) return child_count;
				nr_devices += child_count;
			}

			if(func == 0 && !PCI_HEADER_TYPE_IS_MULTIFN(pci_dev->header_type))
				break;
		}
	}
	return nr_devices;
}

int pci_enumerate_bus(device_t *parent, uint16_t segment, uint8_t bus) {
	struct pci_enumeration_context context = {0};
	return pci_enumerate_bus_inner(parent, segment, bus, &context);
}

void pci_bus_init(void) {
	list_init(&g_pci_bus.devices);
	list_init(&g_pci_bus.drivers);

	pci_config_access_init_arch();
}

pci_device_t *pci_find_device(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func) {
	list_node_t *pos;
	list_for_each(pos, &g_pci_bus.devices) {
		pci_device_t *pci_dev = container_of(pos, pci_device_t, meta.bus_node);
		if(pci_dev->segment == segment && pci_dev->bus == bus
				&& pci_dev->dev == dev && pci_dev->func == func)
			return pci_dev;
	}
	return NULL;
}

void pci_print_device(pci_device_t *dev) {
	printk("pci: %04x:%02x:%02x.%x %04x:%04x (class %02x%02x, prog-if %02x)\n",
								dev->segment,
								dev->bus,
								dev->dev,
								dev->func,
								dev->vendor_id,
								dev->device_id,
								dev->class_code,
								dev->subclass,
								dev->prog_if);
}
