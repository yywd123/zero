#include <acpi/acpi.h>
#include <acpi/dmar.h>
#include <uacpi/namespace.h>
#include <uacpi/utilities.h>
#include <uacpi/uacpi.h>
#include <uacpi/resources.h>

#include <kernel/log.h>
#include <kernel/device.h>
#include <kernel/paging.h>
#include <drv/platform.h>
#include <drv/pci.h>

#include <mm/kmalloc.h>
#include <kernel/device_resource.h>

#include <utils/list.h>
#include <utils/memutils.h>
#include <utils/string.h>
#include <utils/debug.h>

#include <efi/efi.h>

#define MAX_ANCESTOR_DEPTH 128
#define MAX_BUS_DEPTH 32
#define ACPI_DEVICE_RESOURCE_METADATA_MAX_BYTES 1024U

struct acpi_visit_ctx {
	device_t *ancestor_stack[MAX_ANCESTOR_DEPTH];
	uacpi_namespace_node *ancestor_nodes[MAX_ANCESTOR_DEPTH];
	int ancestor_sp;
	uint16_t pci_segment_stack[MAX_BUS_DEPTH];
	int pci_bus_stack[MAX_BUS_DEPTH];
	int pci_bus_sp;
	bool provides_pci_bus[MAX_ANCESTOR_DEPTH];
	device_t *acpi_root;
};

device_t *g_acpi_root_device;

#define ACPI_RSDP_V1_SIZE 20

static bool acpi_checksum_valid(const void *table, size_t length) {
	const uint8_t *bytes = table;
	uint8_t checksum = 0;
	for(size_t i = 0; i < length; i++) checksum += bytes[i];
	return checksum == 0;
}

int acpi_validate_rsdp(const struct acpi_rsdp *rsdp, size_t mapped_size) {
	static const char signature[8] = { 'R', 'S', 'D', ' ', 'P', 'T', 'R', ' ' };
	if(!rsdp || mapped_size < ACPI_RSDP_V1_SIZE
			|| memcmp(rsdp->signature, signature, sizeof(signature)) != 0
			|| !acpi_checksum_valid(rsdp, ACPI_RSDP_V1_SIZE))
		return -EINVAL;

	if(rsdp->revision == 0) return 0;
	if(rsdp->revision < 2 || mapped_size < sizeof(*rsdp)
			|| rsdp->length < sizeof(*rsdp)
			|| rsdp->length > mapped_size
			|| !acpi_checksum_valid(rsdp, rsdp->length))
		return -EINVAL;
	return 0;
}

int acpi_madt_for_each(const struct acpi_madt *madt,
		acpi_madt_entry_callback_t callback, void *context) {
	if(!madt || !callback || madt->hdr.length < sizeof(*madt)) return -EINVAL;

	size_t remaining = madt->hdr.length - sizeof(*madt);
	const uint8_t *cursor = (const uint8_t *)madt->entries;
	while(remaining > 0) {
		if(remaining < sizeof(struct acpi_entry_hdr)) return -EINVAL;
		const struct acpi_entry_hdr *entry =
			(const struct acpi_entry_hdr *)cursor;
		if(entry->length < sizeof(*entry) || entry->length > remaining)
			return -EINVAL;

		int ret = callback(entry, context);
		if(ret != 0) return ret;
		cursor += entry->length;
		remaining -= entry->length;
	}
	return 0;
}

static bool madt_interrupt_flags_valid(uint16_t flags) {
	uint16_t polarity = flags & ACPI_MADT_POLARITY_MASK;
	uint16_t triggering = flags & ACPI_MADT_TRIGGERING_MASK;
	return (polarity == ACPI_MADT_POLARITY_CONFORMING
			|| polarity == ACPI_MADT_POLARITY_ACTIVE_HIGH
			|| polarity == ACPI_MADT_POLARITY_ACTIVE_LOW)
		&& (triggering == ACPI_MADT_TRIGGERING_CONFORMING
			|| triggering == ACPI_MADT_TRIGGERING_EDGE
			|| triggering == ACPI_MADT_TRIGGERING_LEVEL)
		&& (flags & ~(ACPI_MADT_POLARITY_MASK
			| ACPI_MADT_TRIGGERING_MASK)) == 0;
}

static int acpi_interrupt_topology_entry(
		const struct acpi_entry_hdr *entry, void *context) {
	struct acpi_interrupt_topology *topology = context;
	if(entry->type == ACPI_MADT_ENTRY_TYPE_IOAPIC) {
		if(entry->length < sizeof(struct acpi_madt_ioapic)
				|| topology->ioapic_count == ACPI_MAX_IOAPICS)
			return -EINVAL;
		const struct acpi_madt_ioapic *ioapic =
			(const struct acpi_madt_ioapic *)entry;
		if(ioapic->address == 0) return -EINVAL;
		for(size_t i = 0; i < topology->ioapic_count; i++) {
			if(topology->ioapics[i].id == ioapic->id
					|| topology->ioapics[i].address == ioapic->address
					|| topology->ioapics[i].gsi_base == ioapic->gsi_base)
				return -EINVAL;
		}
		topology->ioapics[topology->ioapic_count++] = *ioapic;
		return 0;
	}

	if(entry->type == ACPI_MADT_ENTRY_TYPE_INTERRUPT_SOURCE_OVERRIDE) {
		if(entry->length < sizeof(
				struct acpi_madt_interrupt_source_override)
				|| topology->override_count == ACPI_MAX_INTERRUPT_OVERRIDES)
			return -EINVAL;
		const struct acpi_madt_interrupt_source_override *override =
			(const struct acpi_madt_interrupt_source_override *)entry;
		/* ACPI defines ISO bus 0 as ISA. Other buses need a bus-specific model. */
		if(override->bus != 0 || !madt_interrupt_flags_valid(override->flags))
			return -EINVAL;
		for(size_t i = 0; i < topology->override_count; i++) {
			if(topology->overrides[i].source == override->source
					|| topology->overrides[i].gsi == override->gsi)
				return -EINVAL;
		}
		topology->overrides[topology->override_count++] = *override;
	}
	return 0;
}

int acpi_madt_parse_interrupt_topology(const struct acpi_madt *madt,
		struct acpi_interrupt_topology *topology) {
	if(!topology) return -EINVAL;
	memset(topology, 0, sizeof(*topology));
	int ret = acpi_madt_for_each(madt, acpi_interrupt_topology_entry,
		topology);
	if(ret != 0 || topology->ioapic_count == 0) return -EINVAL;
	return 0;
}

static int acpi_madt_route_isa_irq_with_defaults(
		const struct acpi_interrupt_topology *topology, uint8_t source,
		uint16_t default_flags, uint32_t *gsi, uint16_t *flags) {
	if(!topology || !gsi || !flags
			|| !madt_interrupt_flags_valid(default_flags))
		return -EINVAL;
	*gsi = source;
	*flags = default_flags;
	for(size_t i = 0; i < topology->override_count; i++) {
		const struct acpi_madt_interrupt_source_override *override =
			&topology->overrides[i];
		if(override->source != source) continue;
		*gsi = override->gsi;
		*flags = override->flags;
		/* ISO conforming attributes inherit the ISA bus defaults. */
		if((*flags & ACPI_MADT_POLARITY_MASK)
				== ACPI_MADT_POLARITY_CONFORMING)
			*flags |= default_flags & ACPI_MADT_POLARITY_MASK;
		if((*flags & ACPI_MADT_TRIGGERING_MASK)
				== ACPI_MADT_TRIGGERING_CONFORMING)
			*flags |= default_flags & ACPI_MADT_TRIGGERING_MASK;
		break;
	}
	return 0;
}

int acpi_madt_route_isa_irq(const struct acpi_interrupt_topology *topology,
		uint8_t source, uint32_t *gsi, uint16_t *flags) {
	return acpi_madt_route_isa_irq_with_defaults(topology, source,
		ACPI_MADT_POLARITY_ACTIVE_HIGH | ACPI_MADT_TRIGGERING_EDGE,
		gsi, flags);
}

int acpi_madt_route_sci_irq(const struct acpi_interrupt_topology *topology,
		uint8_t source, uint32_t *gsi, uint16_t *flags) {
	return acpi_madt_route_isa_irq_with_defaults(topology, source,
		ACPI_MADT_POLARITY_ACTIVE_LOW | ACPI_MADT_TRIGGERING_LEVEL,
		gsi, flags);
}

bool acpi_device_sta_enabled(uint64_t sta) {
	return (sta & 0x0b) == 0x0b;
}

bool acpi_pci_adr_decode(uint64_t adr, uint8_t *device, uint8_t *function) {
	if(!device || !function || (adr & ~0x001f0007ULL) != 0) return false;
	*device = (uint8_t)(adr >> 16);
	*function = (uint8_t)adr;
	return true;
}

bool acpi_pci_adr_context_valid(bool parent_provides_pci_bus,
		bool pci_bus_available, bool direct_parent_matches) {
	return parent_provides_pci_bus && pci_bus_available
		&& direct_parent_matches;
}

static void acpi_dump_id(const char *label, const uacpi_id_string *id) {
	if(!id || !id->value || id->size == 0) return;
	size_t length = id->size - 1;
	if(length > 255) {
		printk(" %s=<invalid-length:%lu>", label, length);
		return;
	}
	printk(" %s=%.*s", label, (int)length, id->value);
}

static void acpi_dump_device_details(const device_t *dev) {
	if(!dev->acpi_node) return;
	uacpi_namespace_node_info *info = NULL;
	if(uacpi_get_namespace_node_info(dev->acpi_node, &info)
			!= UACPI_STATUS_OK)
		return;
	if(info->flags & UACPI_NS_NODE_INFO_HAS_HID)
		acpi_dump_id("hid", &info->hid);
	if(info->flags & UACPI_NS_NODE_INFO_HAS_CID && info->cid.num_ids) {
		printk(" cid=[");
		for(size_t i = 0; i < info->cid.num_ids; i++) {
			if(i != 0) printk(",");
			const uacpi_id_string *id = &info->cid.ids[i];
			if(!id->value || id->size == 0) continue;
			size_t length = id->size - 1;
			if(length <= 255)
				printk("%.*s", (int)length, id->value);
			else
				printk("<invalid-length:%lu>", length);
		}
		printk("]");
	}
	uacpi_free_namespace_node_info(info);
}

static void acpi_attach_node(device_t *dev, uacpi_namespace_node *node) {
	dev->acpi_node = node;
	dev->dump_firmware_details = acpi_dump_device_details;
}

static device_t *current_parent(struct acpi_visit_ctx *ctx) {
	if(ctx->ancestor_sp > 0) return ctx->ancestor_stack[ctx->ancestor_sp - 1];
	return ctx->acpi_root;
}

static int current_bus(struct acpi_visit_ctx *ctx) {
	if(ctx->pci_bus_sp > 0) return ctx->pci_bus_stack[ctx->pci_bus_sp - 1];
	return 0;
}

static uint16_t current_segment(struct acpi_visit_ctx *ctx) {
	if(ctx->pci_bus_sp > 0)
		return ctx->pci_segment_stack[ctx->pci_bus_sp - 1];
	return 0;
}

static void push_pci_bus(struct acpi_visit_ctx *ctx, uint16_t segment,
		uint8_t bus) {
	if(ctx->pci_bus_sp >= MAX_BUS_DEPTH)
		panic("acpi: PCI bridge nesting exceeds %d", MAX_BUS_DEPTH);
	ctx->pci_segment_stack[ctx->pci_bus_sp] = segment;
	ctx->pci_bus_stack[ctx->pci_bus_sp] = bus;
	ctx->pci_bus_sp++;
}

static void push_ancestor(struct acpi_visit_ctx *ctx,
		uacpi_namespace_node *node, device_t *dev, bool provides_pci_bus) {
	if(ctx->ancestor_sp >= MAX_ANCESTOR_DEPTH)
		panic("acpi: device nesting exceeds %d", MAX_ANCESTOR_DEPTH);
	ctx->ancestor_stack[ctx->ancestor_sp] = dev;
	ctx->ancestor_nodes[ctx->ancestor_sp] = node;
	ctx->provides_pci_bus[ctx->ancestor_sp] = provides_pci_bus;
	ctx->ancestor_sp++;
}

static bool direct_parent_provides_pci_bus(struct acpi_visit_ctx *ctx,
		uacpi_namespace_node *node) {
	if(ctx->ancestor_sp <= 0) return false;
	size_t parent_index = (size_t)ctx->ancestor_sp - 1;
	return acpi_pci_adr_context_valid(ctx->provides_pci_bus[parent_index],
		ctx->pci_bus_sp > 0,
		uacpi_namespace_node_parent(node) == ctx->ancestor_nodes[parent_index]);
}

static platform_device_t *register_platform_device(
		const char *path, device_t *parent) {
	platform_device_t *plat = platform_device_register(path, parent);
	if(!plat) panic("acpi: OOM registering platform device %s", path);
	return plat;
}

static bool pnp_id_equal(const uacpi_id_string *candidate, const char *id) {
	if(!candidate || !candidate->value || !id) return false;
	size_t id_size = strlen(id) + 1;
	return candidate->size == id_size
		&& memcmp(candidate->value, id, id_size) == 0;
}

static bool has_pnp_id(uacpi_namespace_node_info *info, const char *id) {
	if((info->flags & UACPI_NS_NODE_INFO_HAS_HID)
			&& pnp_id_equal(&info->hid, id))
		return true;

	if(info->flags & UACPI_NS_NODE_INFO_HAS_CID) {
		for(uacpi_u32 i = 0; i < info->cid.num_ids; i++) {
			if(pnp_id_equal(&info->cid.ids[i], id))
				return true;
		}
	}
	return false;
}

static bool is_pci_root_bridge(uacpi_namespace_node_info *info) {
	return has_pnp_id(info, "PNP0A03") || has_pnp_id(info, "PNP0A08");
}

struct acpi_crs_count_ctx {
	size_t nr_mem_io;
};

static bool acpi_resource_get_range(uacpi_resource *res,
		resource_type_t *out_type, uintptr_t *out_start, uintptr_t *out_end) {
	uacpi_u64 start;
	uacpi_u64 length;
	resource_type_t type;

	switch(res->type) {
	case UACPI_RESOURCE_TYPE_IO:
		type = RESOURCE_IO;
		start = res->io.minimum;
		length = res->io.length;
		break;
	case UACPI_RESOURCE_TYPE_FIXED_IO:
		type = RESOURCE_IO;
		start = res->fixed_io.address;
		length = res->fixed_io.length;
		break;
	case UACPI_RESOURCE_TYPE_FIXED_MEMORY32:
		type = RESOURCE_MEM;
		start = res->fixed_memory32.address;
		length = res->fixed_memory32.length;
		break;
	case UACPI_RESOURCE_TYPE_ADDRESS16:
		if(res->address16.common.direction != UACPI_CONSUMER
				|| (res->address16.common.type != UACPI_RANGE_IO
					&& res->address16.common.type != UACPI_RANGE_MEMORY))
			return false;
		type = res->address16.common.type == UACPI_RANGE_IO
			? RESOURCE_IO : RESOURCE_MEM;
		start = res->address16.minimum;
		length = res->address16.address_length;
		break;
	case UACPI_RESOURCE_TYPE_ADDRESS32:
		if(res->address32.common.direction != UACPI_CONSUMER
				|| (res->address32.common.type != UACPI_RANGE_IO
					&& res->address32.common.type != UACPI_RANGE_MEMORY))
			return false;
		type = res->address32.common.type == UACPI_RANGE_IO
			? RESOURCE_IO : RESOURCE_MEM;
		start = res->address32.minimum;
		length = res->address32.address_length;
		break;
	case UACPI_RESOURCE_TYPE_ADDRESS64:
		if(res->address64.common.direction != UACPI_CONSUMER
				|| (res->address64.common.type != UACPI_RANGE_IO
					&& res->address64.common.type != UACPI_RANGE_MEMORY))
			return false;
		type = res->address64.common.type == UACPI_RANGE_IO
			? RESOURCE_IO : RESOURCE_MEM;
		start = res->address64.minimum;
		length = res->address64.address_length;
		break;
	default:
		return false;
	}

	if(length == 0 || start > UINTPTR_MAX
			|| length - 1 > UINTPTR_MAX - (uintptr_t)start)
		return false;

	*out_type = type;
	*out_start = (uintptr_t)start;
	*out_end = (uintptr_t)start + (uintptr_t)length - 1;
	return true;
}

static uacpi_iteration_decision acpi_crs_count_cb(void *user, uacpi_resource *res) {
	struct acpi_crs_count_ctx *ctx = user;
	resource_type_t type;
	uintptr_t start;
	uintptr_t end;
	if(acpi_resource_get_range(res, &type, &start, &end)) {
		if(ctx->nr_mem_io != SIZE_MAX) ctx->nr_mem_io++;
	}

	return UACPI_ITERATION_DECISION_CONTINUE;
}

struct acpi_crs_fill_ctx {
	device_t *dev;
	size_t idx;
	size_t capacity;
};

static uacpi_iteration_decision acpi_crs_fill_cb(void *user, uacpi_resource *res) {
	struct acpi_crs_fill_ctx *ctx = user;
	resource_type_t type;
	uintptr_t start;
	uintptr_t end;
	if(acpi_resource_get_range(res, &type, &start, &end)) {
		if(ctx->idx >= ctx->capacity)
			panic("acpi: _CRS changed while populating device %s",
				ctx->dev->name);
		resource_t *r = &ctx->dev->resources[ctx->idx++];
		r->type = type;
		r->start = start;
		r->end = end;
		return UACPI_ITERATION_DECISION_CONTINUE;
	}

	switch (res->type) {
	case UACPI_RESOURCE_TYPE_IRQ:
		if (res->irq.num_irqs > 0) {
			ctx->dev->irq = res->irq.irqs[0];
			ctx->dev->irq_valid = true;
		}
		break;
	case UACPI_RESOURCE_TYPE_EXTENDED_IRQ:
		if (res->extended_irq.num_irqs > 0) {
			ctx->dev->irq = res->extended_irq.irqs[0];
			ctx->dev->irq_valid = true;
		}
		break;
	default:
		break;
	}

	return UACPI_ITERATION_DECISION_CONTINUE;
}

static void acpi_platform_dev_populate_resources(device_t *dev) {
	if (!dev->acpi_node) return;

	uacpi_resources *resources;
	if (uacpi_unlikely_error(uacpi_get_current_resources(dev->acpi_node, &resources)))
		return;

	struct acpi_crs_count_ctx count_ctx = {0};
	uacpi_for_each_resource(resources, acpi_crs_count_cb, &count_ctx);

	if(count_ctx.nr_mem_io
			> ACPI_DEVICE_RESOURCE_METADATA_MAX_BYTES / sizeof(resource_t)
			|| count_ctx.nr_mem_io > INT32_MAX) {
		uacpi_free_resources(resources);
		panic("acpi: too many resources for device %s: %lu",
			dev->name, count_ctx.nr_mem_io);
	}
	if(count_ctx.nr_mem_io > 0) {
		dev->resources = kmalloc(count_ctx.nr_mem_io * sizeof(resource_t), 0);
		if(!dev->resources) {
			uacpi_free_resources(resources);
			panic("acpi: OOM allocating resources for device %s", dev->name);
		}
	}
	dev->nr_resources = count_ctx.nr_mem_io;

	struct acpi_crs_fill_ctx fill_ctx = {
		.dev = dev,
		.idx = 0,
		.capacity = count_ctx.nr_mem_io,
	};
	uacpi_for_each_resource(resources, acpi_crs_fill_cb, &fill_ctx);

	uacpi_free_resources(resources);
}

static uacpi_iteration_decision discoder_cb_descending(void *user, uacpi_namespace_node *node, uacpi_u32 depth) {
	(void)depth;

	struct acpi_visit_ctx *ctx = user;
	device_t *parent = current_parent(ctx);

	uacpi_namespace_node_info *info = NULL;
	uacpi_status ret = uacpi_get_namespace_node_info(node, &info);
	if(uacpi_unlikely_error(ret)) return UACPI_ITERATION_DECISION_NEXT_PEER;

	/* _STA absent means present/enabled/functioning. Evaluation errors are not
	 * absence and must not publish a device with unknown firmware state. */
	uacpi_u64 sta = 0x0f;
	ret = uacpi_eval_simple_integer(node, "_STA", &sta);
	if(ret != UACPI_STATUS_OK && ret != UACPI_STATUS_NOT_FOUND) {
		printk("acpi: skipping device after _STA failure: %s\n",
			uacpi_status_to_string(ret));
		uacpi_free_namespace_node_info(info);
		return UACPI_ITERATION_DECISION_NEXT_PEER;
	}
	if(!acpi_device_sta_enabled(sta)) {
		uacpi_free_namespace_node_info(info);
		return UACPI_ITERATION_DECISION_NEXT_PEER;
	}

	const uacpi_char *path = uacpi_namespace_node_generate_absolute_path(node);
	if(!path) panic("acpi: OOM generating namespace path");

	bool bus_changed = false;
	uacpi_iteration_decision decision = UACPI_ITERATION_DECISION_CONTINUE;

	if(is_pci_root_bridge(info)) {
		platform_device_t *plat = register_platform_device(path, parent);
		acpi_attach_node(&plat->meta, node);
		acpi_platform_dev_populate_resources(&plat->meta);

		uacpi_u64 value;
		uint16_t segment = 0;
		uint8_t bus = 0;
		if(uacpi_eval_simple_integer(node, "_SEG", &value) == UACPI_STATUS_OK) {
			if(value > UINT16_MAX) panic("acpi: PCI _SEG out of range: %lu", value);
			segment = value;
		}
		if(uacpi_eval_simple_integer(node, "_BBN", &value) == UACPI_STATUS_OK) {
			if(value > UINT8_MAX) panic("acpi: PCI _BBN out of range: %lu", value);
			bus = value;
		}
		if(!pci_config_available(segment, bus))
			panic("acpi: no PCI config access for segment %u bus %u",
				segment, bus);

		push_pci_bus(ctx, segment, bus);
		bus_changed = true;

		int nr_devices = pci_enumerate_bus(&plat->meta, segment, bus);
		if(nr_devices < 0)
			panic("acpi: PCI enumeration failed for %u:%u: %d",
				segment, bus, nr_devices);

		push_ancestor(ctx, node, &plat->meta, bus_changed);

	} else if((info->flags & UACPI_NS_NODE_INFO_HAS_ADR)
			&& direct_parent_provides_pci_bus(ctx, node)) {
		uacpi_u64 adr = info->adr;
		uint8_t dev_nr;
		uint8_t func_nr;
		if(!acpi_pci_adr_decode(adr, &dev_nr, &func_nr)) {
			printk("acpi: skipping invalid PCI _ADR 0x%lx for %s\n", adr, path);
			decision = UACPI_ITERATION_DECISION_NEXT_PEER;
			goto next_peer;
		}
		int bus_nr = current_bus(ctx);
		uint16_t segment = current_segment(ctx);

		pci_device_t *pci_dev = pci_find_device(segment, bus_nr, dev_nr, func_nr);
		if(pci_dev) {
			acpi_attach_node(&pci_dev->meta, node);

			if(PCI_HEADER_TYPE(pci_dev->header_type) == PCI_HEADER_TYPE_BRIDGE) {
				if(!pci_dev->bridge_bus_valid)
					panic("acpi: PCI bridge routing was not frozen");
				push_pci_bus(ctx, segment, pci_dev->bridge_secondary_bus);
				bus_changed = true;
				// debug_msg("acpi: PCI bridge %s (%02x:%02x.%x -> sec=%d)",
				// 					path,
				// 					bus_nr,
				// 					dev_nr,
				// 					func_nr,
				// 					sec_bus);
			} else {
				// debug_msg("acpi: PCI device %s (%02x:%02x.%x)",
				// 					path,
				// 					bus_nr,
				// 					dev_nr,
				// 					func_nr);
			}
			push_ancestor(ctx, node, &pci_dev->meta, bus_changed);
		} else {
			platform_device_t *plat = register_platform_device(path, parent);
			acpi_attach_node(&plat->meta, node);
			acpi_platform_dev_populate_resources(&plat->meta);
			push_ancestor(ctx, node, &plat->meta, false);
			// debug_msg("acpi: PCI device %s (%02x:%02x.%x) unclaimed -> platform",
			// 					path,
			// 					bus_nr,
			// 					dev_nr,
			// 					func_nr);
		}
	} else {
		platform_device_t *plat = register_platform_device(path, parent);
		acpi_attach_node(&plat->meta, node);
		acpi_platform_dev_populate_resources(&plat->meta);
		push_ancestor(ctx, node, &plat->meta, false);
		// debug_msg("acpi: platform device %s", path);
	}


next_peer:
	uacpi_free_namespace_node_info(info);
	uacpi_free_absolute_path(path);

	return decision;
}

static uacpi_iteration_decision
discover_cb_ascending(void *user, uacpi_namespace_node *node, uacpi_u32 depth) {
	(void)depth;

	struct acpi_visit_ctx *ctx = user;

	if(ctx->ancestor_sp > 0
			&& ctx->ancestor_nodes[ctx->ancestor_sp - 1] == node) {
		ctx->ancestor_sp--;
		if(ctx->provides_pci_bus[ctx->ancestor_sp] && ctx->pci_bus_sp > 0)
			ctx->pci_bus_sp--;
	}

	return UACPI_ITERATION_DECISION_CONTINUE;
}

void acpi_init() {
	guid_t acpiv1_guid = EFI_ACPI_1_TABLE_GUID;
	guid_t acpiv2_guid = EFI_ACPI_2_TABLE_GUID;

	efi_system_table_t *st = g_efi_system_table;
	if(!st || !st->conf_tables)
		panic("acpi: EFI configuration table is unavailable");
	uintptr_t tables_phys = efi_pointer_to_physical(st->conf_tables);
	efi_configuration_table_t *tables =
		(efi_configuration_table_t *)vmem_higher_half(tables_phys);

	uintptr_t acpiv1_rsdp = 0;
	uintptr_t acpiv2_rsdp = 0;

	uint64_t n = st->conf_table_nentries;
	if(n > SIZE_MAX / sizeof(*tables))
		panic("acpi: EFI configuration table count is invalid: %lu", n);
	if(n == 0 || !paging_physical_range_in_direct_map_window(tables_phys,
			n * sizeof(*tables)))
		panic("acpi: EFI configuration table is outside direct map");
	for(uint64_t i = 0; i < n; ++i) {
		if(memcmp(&tables[i].guid, &acpiv1_guid, sizeof(guid_t)) == 0) {
			acpiv1_rsdp = (uintptr_t)tables[i].table;
		}

		if(memcmp(&tables[i].guid, &acpiv2_guid, sizeof(guid_t)) == 0) {
			acpiv2_rsdp = (uintptr_t)tables[i].table;
		}
	}

	uintptr_t rsdp_phys = efi_pointer_to_physical(
		(void *)(acpiv2_rsdp ? acpiv2_rsdp : acpiv1_rsdp));
	if(!paging_physical_range_in_direct_map_window(rsdp_phys, ACPI_RSDP_V1_SIZE))
		panic("acpi: valid RSDP configuration table is missing");
	const struct acpi_rsdp *rsdp =
		(const struct acpi_rsdp *)vmem_higher_half(rsdp_phys);
	size_t rsdp_length = ACPI_RSDP_V1_SIZE;
	if(rsdp->revision >= 2) {
		if(!paging_physical_range_in_direct_map_window(rsdp_phys, sizeof(*rsdp)))
			panic("acpi: RSDP v2 header lies outside direct map");
		rsdp_length = rsdp->length;
	}
	if(!paging_physical_range_in_direct_map_window(rsdp_phys, rsdp_length)
			|| acpi_validate_rsdp(rsdp, rsdp_length) != 0)
		panic("acpi: invalid RSDP signature, revision, length or checksum");
	acpi_save_rsdp(rsdp_phys);

	uint64_t uacpi_flags = UACPI_FLAG_BAD_CSUM_FATAL
		| UACPI_FLAG_BAD_TBL_SIGNATURE_FATAL
		| UACPI_FLAG_PROACTIVE_TBL_CSUM;
	if(uacpi_unlikely_error(uacpi_initialize(uacpi_flags)))
		panic("uacpi: initialization failed");
	dmar_runtime_capture();
}

uacpi_status acpi_load_namespace() {
	uacpi_status ret = uacpi_namespace_load();
	if(uacpi_unlikely_error(ret)) {
		printk("uacpi: namespace load failed: %s\n",
			uacpi_status_to_string(ret));
		return ret;
	}

	ret = uacpi_namespace_initialize();
	if(uacpi_unlikely_error(ret)) {
		printk("uacpi: namespace init failed: %s\n",
			uacpi_status_to_string(ret));
		return ret;
	}

	ret = uacpi_set_interrupt_model(UACPI_INTERRUPT_MODEL_IOAPIC);
	if(uacpi_unlikely_error(ret))
		printk("uacpi: IOAPIC interrupt model failed: %s\n",
			uacpi_status_to_string(ret));
	return ret;
}

void acpi_discover_devices() {
	platform_device_t *root = platform_device_register("\\_SB", NULL);
	if(!root) panic("acpi: OOM registering namespace root");
	g_acpi_root_device = &root->meta;

	struct acpi_visit_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.acpi_root = g_acpi_root_device;

	uacpi_status ret = uacpi_namespace_for_each_child(uacpi_namespace_root(),
															 discoder_cb_descending,
																 discover_cb_ascending,
																 UACPI_OBJECT_DEVICE_BIT,
															 UACPI_MAX_DEPTH_ANY,
															 &ctx);
	if(uacpi_unlikely_error(ret))
		panic("acpi: namespace discovery failed: %s", uacpi_status_to_string(ret));
	dmar_runtime_pci_ready();

	printk("acpi: discovery complete\n");
}

void acpi_dump_device_tree(void) {
	device_dump_tree(g_acpi_root_device);
}
