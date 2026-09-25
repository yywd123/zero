#include <acpi/acpi.h>
#include <acpi/dmar.h>
#include <boot/environment.h>
#include <uacpi/namespace.h>
#include <uacpi/utilities.h>
#include <uacpi/uacpi.h>
#include <kernel/log.h>
#include <kernel/device_graph.h>
#include <kernel/device_graph_pci.h>
#include <kernel/device_graph_firmware.h>
#include <kernel/firmware/fact.h>
#include <drv/pci.h>

#include <utils/list.h>
#include <utils/memutils.h>
#include <utils/string.h>
#include <kernel/panic.h>

#define MAX_ANCESTOR_DEPTH 128
#define MAX_BUS_DEPTH 32
struct acpi_ancestor_frame {
	uacpi_namespace_node *node;
	bool provides_pci_bus;
};
struct acpi_visit_ctx {
	struct acpi_ancestor_frame ancestors[MAX_ANCESTOR_DEPTH];
	int ancestor_depth;
	uint16_t pci_segment_stack[MAX_BUS_DEPTH];
	int pci_bus_stack[MAX_BUS_DEPTH];
	int pci_bus_depth;
};

static uintptr_t g_acpi_rsdp_physical;
static device_graph_t g_acpi_device_graph;
#define ACPI_MAX_PCI_FACTS 256U
static acpi_pci_fact_t g_acpi_pci_facts[ACPI_MAX_PCI_FACTS];
static size_t g_acpi_pci_fact_count;

static uint64_t acpi_namespace_key(const uacpi_namespace_node *node) {
	const uacpi_char *path = uacpi_namespace_node_generate_absolute_path(node);
	if(!path) return 0;
	uint64_t hash = UINT64_C(1469598103934665603);
	for(const unsigned char *cursor = (const unsigned char *)path; *cursor;
			cursor++) {
		hash ^= *cursor;
		hash *= UINT64_C(1099511628211);
	}
	uacpi_free_absolute_path(path);
	return hash ? hash : 1;
}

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

static int current_bus(struct acpi_visit_ctx *ctx) {
	if(ctx->pci_bus_depth > 0) return ctx->pci_bus_stack[ctx->pci_bus_depth - 1];
	return 0;
}

static uint16_t current_segment(struct acpi_visit_ctx *ctx) {
	if(ctx->pci_bus_depth > 0)
		return ctx->pci_segment_stack[ctx->pci_bus_depth - 1];
	return 0;
}

static void push_pci_bus(struct acpi_visit_ctx *ctx, uint16_t segment,
		uint8_t bus) {
	if(ctx->pci_bus_depth >= MAX_BUS_DEPTH)
		panic("acpi: PCI bridge nesting exceeds %d", MAX_BUS_DEPTH);
	ctx->pci_segment_stack[ctx->pci_bus_depth] = segment;
	ctx->pci_bus_stack[ctx->pci_bus_depth] = bus;
	ctx->pci_bus_depth++;
}

static void push_ancestor(struct acpi_visit_ctx *ctx,
		uacpi_namespace_node *node, bool provides_pci_bus) {
	if(ctx->ancestor_depth >= MAX_ANCESTOR_DEPTH)
		panic("acpi: device nesting exceeds %d", MAX_ANCESTOR_DEPTH);
	ctx->ancestors[ctx->ancestor_depth] = (struct acpi_ancestor_frame) {
		.node = node,
		.provides_pci_bus = provides_pci_bus,
	};
	ctx->ancestor_depth++;
}

static bool direct_parent_provides_pci_bus(struct acpi_visit_ctx *ctx,
		uacpi_namespace_node *node) {
	if(ctx->ancestor_depth <= 0) return false;
	size_t parent_index = (size_t)ctx->ancestor_depth - 1;
	return acpi_pci_adr_context_valid(ctx->ancestors[parent_index].provides_pci_bus,
		ctx->pci_bus_depth > 0,
		uacpi_namespace_node_parent(node) == ctx->ancestors[parent_index].node);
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

static uacpi_iteration_decision discover_cb_descending(void *user,
		uacpi_namespace_node *node, uacpi_u32 depth) {
	(void)depth;

	struct acpi_visit_ctx *ctx = user;

	uacpi_namespace_node_info *info = NULL;
	uacpi_status ret = uacpi_get_namespace_node_info(node, &info);
	if(uacpi_unlikely_error(ret)) return UACPI_ITERATION_DECISION_NEXT_PEER;

	/* Missing _STA means present/enabled/functioning; evaluation errors are not. */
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

	bool bus_changed = false;
	uacpi_iteration_decision decision = UACPI_ITERATION_DECISION_CONTINUE;

	if(is_pci_root_bridge(info)) {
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

		int nr_devices = pci_enumerate_segment(NULL, segment, bus);
		if(nr_devices < 0)
			panic("acpi: PCI enumeration failed for %u:%u: %d",
				segment, bus, nr_devices);

		push_ancestor(ctx, node, bus_changed);

	} else if((info->flags & UACPI_NS_NODE_INFO_HAS_ADR)
			&& direct_parent_provides_pci_bus(ctx, node)) {
		uacpi_u64 adr = info->adr;
		uint8_t dev_nr;
		uint8_t func_nr;
		if(!acpi_pci_adr_decode(adr, &dev_nr, &func_nr)) {
			printk("acpi: skipping invalid PCI _ADR 0x%lx\n", adr);
			decision = UACPI_ITERATION_DECISION_NEXT_PEER;
			goto next_peer;
		}
		int bus_nr = current_bus(ctx);
		uint16_t segment = current_segment(ctx);

		pci_function_location_t location = {
			.segment = segment,
			.bus = bus_nr,
			.device = dev_nr,
			.function = func_nr,
		};
		pci_function_fact_t pci_dev;
		if(pci_function_current_fact(&location, &pci_dev) == 0) {
			acpi_pci_observation_t observation = {
				.provider = {.provider_id = FIRMWARE_PROVIDER_ACPI,
					.generation = 1},
				.namespace_key = acpi_namespace_key(node),
				.segment = segment,
				.bus = bus_nr,
				.device = dev_nr,
				.function = func_nr,
				.state = ((sta & BIT(0)) ? ACPI_PCI_OBSERVATION_PRESENT : 0)
					| ((sta & BIT(1)) ? ACPI_PCI_OBSERVATION_ENABLED : 0)
					| ((sta & BIT(3)) ? ACPI_PCI_OBSERVATION_FUNCTIONING : 0),
			};
			acpi_pci_fact_t firmware;
			if(acpi_pci_fact_from_observation(&observation, &firmware) == 0) {
				if(g_acpi_pci_fact_count == ACPI_MAX_PCI_FACTS)
					panic("acpi: typed PCI fact buffer exhausted");
				g_acpi_pci_facts[g_acpi_pci_fact_count++] = firmware;
			}
			if(PCI_HEADER_TYPE(pci_dev.header_type) == PCI_HEADER_TYPE_BRIDGE) {
				if(!pci_dev.bridge_bus_valid)
					panic("acpi: PCI bridge routing was not frozen");
				push_pci_bus(ctx, segment, pci_dev.bridge_secondary_bus);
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
			push_ancestor(ctx, node, bus_changed);
		} else {
			push_ancestor(ctx, node, false);
			// debug_msg("acpi: PCI device (%02x:%02x.%x) unresolved",
			// 					path,
			// 					bus_nr,
			// 					dev_nr,
			// 					func_nr);
		}
	} else {
		push_ancestor(ctx, node, false);
	}


next_peer:
	uacpi_free_namespace_node_info(info);

	return decision;
}

static uacpi_iteration_decision
discover_cb_ascending(void *user, uacpi_namespace_node *node, uacpi_u32 depth) {
	(void)depth;

	struct acpi_visit_ctx *ctx = user;

	if(ctx->ancestor_depth > 0
			&& ctx->ancestors[ctx->ancestor_depth - 1].node == node) {
		ctx->ancestor_depth--;
		if(ctx->ancestors[ctx->ancestor_depth].provides_pci_bus
				&& ctx->pci_bus_depth > 0)
			ctx->pci_bus_depth--;
	}

	return UACPI_ITERATION_DECISION_CONTINUE;
}

typedef struct acpi_boot_context {
	const struct acpi_rsdp *rsdp;
	uintptr_t rsdp_physical;
	size_t rsdp_length;
} acpi_boot_context_t;

static int acpi_import_firmware_tables(void *consumer_private,
		const boot_firmware_table_query_ops_t *queries,
		boot_query_scope_t *scope) {
	acpi_boot_context_t *context = consumer_private;
	boot_firmware_table_view_t view;
	int ret = queries->find(scope, BOOT_FIRMWARE_TABLE_ACPI_RSDP, &view);
	if(ret != 0) return ret;
	if(view.lifetime != BOOT_VIEW_PERSISTENT
			|| acpi_validate_rsdp(view.bytes, view.byte_length) != 0)
		return -EINVAL;
	context->rsdp = view.bytes;
	context->rsdp_physical = view.physical_start;
	context->rsdp_length = view.byte_length;
	return 0;
}

uint64_t acpi_rsdp_physical(void) {
	return g_acpi_rsdp_physical;
}

void acpi_init() {
	acpi_boot_context_t context = {0};
	int ret = boot_env_with_firmware_tables(acpi_import_firmware_tables,
		&context);
	if(ret != 0 || !context.rsdp || context.rsdp_length < ACPI_RSDP_V1_SIZE)
		panic("acpi: boot environment table handoff failed: %d", ret);
	g_acpi_rsdp_physical = context.rsdp_physical;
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

void acpi_discover_pci_topology() {
	struct acpi_visit_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	g_acpi_pci_fact_count = 0;
	static pci_topology_snapshot_t pci_snapshot;

	uacpi_status ret = uacpi_namespace_for_each_child(uacpi_namespace_root(),
										 discover_cb_descending,
																 discover_cb_ascending,
																 UACPI_OBJECT_DEVICE_BIT,
															 UACPI_MAX_DEPTH_ANY,
															 &ctx);
	if(uacpi_unlikely_error(ret))
		panic("acpi: namespace discovery failed: %s", uacpi_status_to_string(ret));
	if(pci_topology_snapshot_capture(&pci_snapshot) != 0
			|| pci_topology_validate(&pci_snapshot) != 0)
		panic("acpi: failed to snapshot PCI topology");
	device_graph_init(&g_acpi_device_graph, pci_snapshot.generation);
	if(device_graph_reconcile_pci(&g_acpi_device_graph, &pci_snapshot) != 0)
		panic("acpi: failed to establish device graph");
	for(size_t i = 0; i < g_acpi_pci_fact_count; i++) {
		int attach_ret = device_graph_attach_acpi_fact(&g_acpi_device_graph,
			&g_acpi_pci_facts[i]);
		if(attach_ret != 0 && attach_ret != -EEXIST)
			printk("acpi: PCI fact attachment unresolved: %d\n", attach_ret);
	}
	dmar_runtime_pci_ready();

	printk("acpi: discovery complete\n");
}

const device_graph_t *acpi_runtime_device_graph(void) {
	return &g_acpi_device_graph;
}
