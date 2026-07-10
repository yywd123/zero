#include <acpi/acpi.h>
#include <uacpi/namespace.h>
#include <uacpi/utilities.h>
#include <uacpi/uacpi.h>
#include <uacpi/resources.h>

#include <kernel/log.h>
#include <kernel/device.h>
#include <drv/platform.h>
#include <drv/pci.h>

#include <mm/kmalloc.h>
#include <mm/resource.h>

#include <utils/list.h>
#include <utils/memutils.h>
#include <utils/string.h>
#include <utils/debug.h>

#include <efi/efi.h>

#define MAX_ANCESTOR_DEPTH 128
#define MAX_BUS_DEPTH 32

struct acpi_visit_ctx {
	device_t *ancestor_stack[MAX_ANCESTOR_DEPTH];
	int ancestor_sp;
	int pci_bus_stack[MAX_BUS_DEPTH];
	int pci_bus_sp;
	bool bus_pushed[MAX_ANCESTOR_DEPTH];
	device_t *acpi_root;
};

device_t *g_acpi_root_device;

static device_t *current_parent(struct acpi_visit_ctx *ctx) {
	if(ctx->ancestor_sp > 0) return ctx->ancestor_stack[ctx->ancestor_sp - 1];
	return ctx->acpi_root;
}

static int current_bus(struct acpi_visit_ctx *ctx) {
	if(ctx->pci_bus_sp > 0) return ctx->pci_bus_stack[ctx->pci_bus_sp - 1];
	return 0;
}

static bool has_pnp_id(uacpi_namespace_node_info *info, const char *id) {
	size_t len = strlen(id);

	if((info->flags & UACPI_NS_NODE_INFO_HAS_HID) && info->hid.value) {
		if(memcmp(info->hid.value, id, len) == 0) return true;
	}

	if(info->flags & UACPI_NS_NODE_INFO_HAS_CID) {
		for(uacpi_u32 i = 0; i < info->cid.num_ids; i++) {
			if(info->cid.ids[i].value && memcmp(info->cid.ids[i].value, id, len) == 0)
				return true;
		}
	}
	return false;
}

static bool is_pci_root_bridge(uacpi_namespace_node_info *info) {
	return has_pnp_id(info, "PNP0A03") || has_pnp_id(info, "PNP0A08");
}

struct acpi_crs_count_ctx {
	int nr_mem_io;
};

static uacpi_iteration_decision acpi_crs_count_cb(void *user, uacpi_resource *res) {
	struct acpi_crs_count_ctx *ctx = user;

	switch (res->type) {
	case UACPI_RESOURCE_TYPE_IO:
	case UACPI_RESOURCE_TYPE_FIXED_IO:
	case UACPI_RESOURCE_TYPE_FIXED_MEMORY32:
		ctx->nr_mem_io++;
		break;
	case UACPI_RESOURCE_TYPE_ADDRESS16:
	case UACPI_RESOURCE_TYPE_ADDRESS32:
	case UACPI_RESOURCE_TYPE_ADDRESS64: {
		uacpi_resource_address_common *common;
		if (res->type == UACPI_RESOURCE_TYPE_ADDRESS16)
			common = &res->address16.common;
		else if (res->type == UACPI_RESOURCE_TYPE_ADDRESS32)
			common = &res->address32.common;
		else
			common = &res->address64.common;

		if (common->direction == UACPI_CONSUMER)
			ctx->nr_mem_io++;
		break;
	}
	default:
		break;
	}

	return UACPI_ITERATION_DECISION_CONTINUE;
}

struct acpi_crs_fill_ctx {
	device_t *dev;
	int idx;
};

static uacpi_iteration_decision acpi_crs_fill_cb(void *user, uacpi_resource *res) {
	struct acpi_crs_fill_ctx *ctx = user;

	switch (res->type) {
	case UACPI_RESOURCE_TYPE_IO: {
		resource_t *r = &ctx->dev->resources[ctx->idx++];
		r->type = RESOURCE_IO;
		r->start = res->io.minimum;
		r->end = res->io.minimum + res->io.length - 1;
		break;
	}
	case UACPI_RESOURCE_TYPE_FIXED_IO: {
		resource_t *r = &ctx->dev->resources[ctx->idx++];
		r->type = RESOURCE_IO;
		r->start = res->fixed_io.address;
		r->end = res->fixed_io.address + res->fixed_io.length - 1;
		break;
	}
	case UACPI_RESOURCE_TYPE_FIXED_MEMORY32: {
		resource_t *r = &ctx->dev->resources[ctx->idx++];
		r->type = RESOURCE_MEM;
		r->start = res->fixed_memory32.address;
		r->end = res->fixed_memory32.address + res->fixed_memory32.length - 1;
		break;
	}
	case UACPI_RESOURCE_TYPE_ADDRESS16: {
		if (res->address16.common.direction != UACPI_CONSUMER) break;
		resource_t *r = &ctx->dev->resources[ctx->idx++];
		r->type = res->address16.common.type == UACPI_RANGE_IO ? RESOURCE_IO : RESOURCE_MEM;
		r->start = res->address16.minimum;
		r->end = res->address16.minimum + res->address16.address_length - 1;
		break;
	}
	case UACPI_RESOURCE_TYPE_ADDRESS32: {
		if (res->address32.common.direction != UACPI_CONSUMER) break;
		resource_t *r = &ctx->dev->resources[ctx->idx++];
		r->type = res->address32.common.type == UACPI_RANGE_IO ? RESOURCE_IO : RESOURCE_MEM;
		r->start = res->address32.minimum;
		r->end = res->address32.minimum + res->address32.address_length - 1;
		break;
	}
	case UACPI_RESOURCE_TYPE_ADDRESS64: {
		if (res->address64.common.direction != UACPI_CONSUMER) break;
		resource_t *r = &ctx->dev->resources[ctx->idx++];
		r->type = res->address64.common.type == UACPI_RANGE_IO ? RESOURCE_IO : RESOURCE_MEM;
		r->start = res->address64.minimum;
		r->end = res->address64.minimum + res->address64.address_length - 1;
		break;
	}
	case UACPI_RESOURCE_TYPE_IRQ:
		if (res->irq.num_irqs > 0)
			ctx->dev->irq = res->irq.irqs[0];
		break;
	case UACPI_RESOURCE_TYPE_EXTENDED_IRQ:
		if (res->extended_irq.num_irqs > 0)
			ctx->dev->irq = res->extended_irq.irqs[0];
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

	if (count_ctx.nr_mem_io == 0) {
		uacpi_free_resources(resources);
		return;
	}

	dev->resources = kmalloc(count_ctx.nr_mem_io * sizeof(resource_t), 0);
	if (!dev->resources) {
		uacpi_free_resources(resources);
		return;
	}
	dev->nr_resources = count_ctx.nr_mem_io;

	struct acpi_crs_fill_ctx fill_ctx = { .dev = dev, .idx = 0 };
	uacpi_for_each_resource(resources, acpi_crs_fill_cb, &fill_ctx);

	uacpi_free_resources(resources);
}

static uacpi_iteration_decision discoder_cb_descending(void *user, uacpi_namespace_node *node, uacpi_u32 depth) {
	(void)depth;

	struct acpi_visit_ctx *ctx = user;
	device_t *parent = current_parent(ctx);

	uacpi_namespace_node_info *info = NULL;
	uacpi_status ret = uacpi_get_namespace_node_info(node, &info);
	if(uacpi_unlikely_error(ret)) return UACPI_ITERATION_DECISION_CONTINUE;

	const uacpi_char *path = uacpi_namespace_node_generate_absolute_path(node);

	bool bus_changed = false;

	if(is_pci_root_bridge(info)) {
		platform_device_t *plat = platform_device_register(path, parent);
		plat->meta.acpi_node = node;
		acpi_platform_dev_populate_resources(&plat->meta);

		int bus = 0;

		ctx->pci_bus_stack[ctx->pci_bus_sp++] = bus;
		bus_changed = true;

		// printk("acpi: PCI root bridge %s (bus %d)\n", path, bus);
		pci_enumerate_bus(&plat->meta, bus);

		ctx->ancestor_stack[ctx->ancestor_sp++] = &plat->meta;

	} else if(info->flags & UACPI_NS_NODE_INFO_HAS_ADR) {
		uacpi_u64 adr = info->adr;
		int dev_nr = (adr >> 16) & 0xFFFF;
		int func_nr = adr & 0xFFFF;
		int bus_nr = current_bus(ctx);

		pci_device_t *pci_dev = pci_find_device(bus_nr, dev_nr, func_nr);
		if(pci_dev) {
			pci_dev->meta.acpi_node = node;
			ctx->ancestor_stack[ctx->ancestor_sp++] = &pci_dev->meta;

			if(PCI_HEADER_TYPE(pci_dev->header_type) == PCI_HEADER_TYPE_BRIDGE) {
				uint8_t sec_bus =
						pci_read_config(bus_nr, dev_nr, func_nr, PCI_CONFIG_SEC_BUS, 1);
				ctx->pci_bus_stack[ctx->pci_bus_sp++] = sec_bus;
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
		} else {
			platform_device_t *plat = platform_device_register(path, parent);
			plat->meta.acpi_node = node;
			acpi_platform_dev_populate_resources(&plat->meta);
			ctx->ancestor_stack[ctx->ancestor_sp++] = &plat->meta;
			// debug_msg("acpi: PCI device %s (%02x:%02x.%x) unclaimed -> platform",
			// 					path,
			// 					bus_nr,
			// 					dev_nr,
			// 					func_nr);
		}
	} else {
		platform_device_t *plat = platform_device_register(path, parent);
		plat->meta.acpi_node = node;
		acpi_platform_dev_populate_resources(&plat->meta);
		ctx->ancestor_stack[ctx->ancestor_sp++] = &plat->meta;
		// debug_msg("acpi: platform device %s", path);
	}

	ctx->bus_pushed[ctx->ancestor_sp - 1] = bus_changed;

	uacpi_free_namespace_node_info(info);
	uacpi_free_absolute_path(path);

	return UACPI_ITERATION_DECISION_CONTINUE;
}

static uacpi_iteration_decision
discover_cb_ascending(void *user, uacpi_namespace_node *node, uacpi_u32 depth) {
	(void)node;
	(void)depth;

	struct acpi_visit_ctx *ctx = user;

	if(ctx->ancestor_sp > 0) {
		ctx->ancestor_sp--;
		if(ctx->bus_pushed[ctx->ancestor_sp] && ctx->pci_bus_sp > 0)
			ctx->pci_bus_sp--;
	}

	return UACPI_ITERATION_DECISION_CONTINUE;
}

void acpi_init() {
	guid_t acpiv1_guid = EFI_ACPI_1_TABLE_GUID;
	guid_t acpiv2_guid = EFI_ACPI_2_TABLE_GUID;

	efi_system_table_t *st = g_efi_system_table;
	USING(st->conf_tables, tables);

	uintptr_t acpiv1_rsdp = 0;
	uintptr_t acpiv2_rsdp = 0;

	int n = st->conf_table_nentries;
	for(int i = 0; i < n; ++i) {
		if(memcmp(&tables[i].guid, &acpiv1_guid, sizeof(guid_t)) == 0) {
			acpiv1_rsdp = (uintptr_t)tables[i].table;
		}

		if(memcmp(&tables[i].guid, &acpiv2_guid, sizeof(guid_t)) == 0) {
			acpiv2_rsdp = (uintptr_t)tables[i].table;
		}
	}

	acpi_save_rsdp(acpiv2_rsdp ? acpiv2_rsdp : acpiv1_rsdp);

	if(uacpi_unlikely_error(uacpi_initialize(0)))
		panic("uacpi: initialization failed");
}

void acpi_load_namespace() {
	if(uacpi_unlikely_error(uacpi_namespace_load())) {
		printk("uacpi: namespace load failed\n");
		return;
	}

	if(uacpi_unlikely_error(uacpi_namespace_initialize()))
		printk("uacpi: namespace init failed\n");

	uacpi_set_interrupt_model(UACPI_INTERRUPT_MODEL_IOAPIC);
}

void acpi_discover_devices() {
	g_acpi_root_device = &platform_device_register("\\_SB", NULL)->meta;

	struct acpi_visit_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.acpi_root = g_acpi_root_device;

	uacpi_namespace_for_each_child(uacpi_namespace_root(),
																 discoder_cb_descending,
																 discover_cb_ascending,
																 UACPI_OBJECT_DEVICE_BIT,
																 UACPI_MAX_DEPTH_ANY,
																 &ctx);

	printk("acpi: discovery complete\n");
}

void acpi_dump_device_tree(void) {
	device_dump_tree(g_acpi_root_device);
}
