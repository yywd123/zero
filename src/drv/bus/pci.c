#include <drv/pci.h>

#include <mm/kmalloc.h>

#include <stdint.h>
#include <kernel/panic.h>
#include <utils/memutils.h>
#include <utils/string.h>

typedef struct pci_function_record {
	list_node_t list_node;
	pci_function_fact_t fact;
	pci_function_runtime_state_t runtime;
} pci_function_record_t;

static list_node_t g_pci_functions;
static uint64_t g_pci_topology_generation;

#ifdef ZERO_HOST_TEST
static const pci_probe_test_backend_t *pci_probe_test_backend;

void pci_probe_set_test_backend(
	const pci_probe_test_backend_t *backend
) {
	pci_probe_test_backend = backend;
}
#endif

static pci_function_record_t *pci_find_function_record(
	const pci_function_location_t *location
) {
	if(!location)
		return NULL;

	list_node_t *node;
	list_for_each(node, &g_pci_functions) {
		pci_function_record_t *record =
			container_of(node, pci_function_record_t, list_node);

		if(pci_function_location_equal(&record->fact.location, location))
			return record;
	}

	return NULL;
}

typedef struct pci_function_binding {
	const pci_function_fact_t *fact;
	pci_function_runtime_state_t *runtime;
} pci_function_binding_t;

static bool pci_function_current_binding(
	const pci_function_identity_t *identity,
	pci_function_binding_t *binding
) {
	if(!identity || !binding || identity->generation == 0
			|| identity->incarnation == 0)
		return false;

#ifdef ZERO_HOST_TEST
	if(pci_probe_test_backend && pci_probe_test_backend->fact
			&& pci_probe_test_backend->runtime) {
		const pci_function_fact_t *fact = pci_probe_test_backend->fact;
		pci_function_runtime_state_t *runtime = pci_probe_test_backend->runtime;
		pci_function_identity_t fact_identity = pci_function_identity_from_fact(fact);
		if(!pci_function_identity_equal(identity, &fact_identity)
				|| !pci_function_location_equal(&runtime->location, &identity->location)
				|| runtime->generation != identity->generation
				|| runtime->incarnation != identity->incarnation)
			return false;
		*binding = (pci_function_binding_t) {.fact = fact, .runtime = runtime};
		return true;
	}
#endif
	pci_function_record_t *record = pci_find_function_record(&identity->location);
	if(!record)
		return false;
	pci_function_identity_t current = pci_function_identity_from_fact(&record->fact);
	if(!pci_function_identity_equal(identity, &current)
			|| record->runtime.generation != identity->generation
			|| record->runtime.incarnation != identity->incarnation)
		return false;
	*binding = (pci_function_binding_t) {
		.fact = &record->fact,
		.runtime = &record->runtime,
	};
	return true;
}

bool pci_requester_id_checked(
	uint8_t bus,
	uint8_t dev,
	uint8_t func,
	uint16_t *out_requester_id
) {
	if(!out_requester_id || dev > 31 || func > 7)
		return false;

	*out_requester_id = ((uint16_t)bus << 8) | ((uint16_t)dev << 3) | func;
	return true;
}

static uint32_t pci_probe_read_config(
	const pci_function_fact_t *fact,
	uint16_t offset,
	int width
) {
#ifdef ZERO_HOST_TEST
	if(pci_probe_test_backend && pci_probe_test_backend->read)
		return pci_probe_test_backend->read(
			fact->location.segment,
			fact->location.bus,
			fact->location.device,
			fact->location.function,
			offset,
			width);
#endif
	return pci_read_config_segment(
		fact->location.segment,
		fact->location.bus,
		fact->location.device,
		fact->location.function,
		offset,
		width);
}

static void pci_probe_write_config(
	const pci_function_fact_t *fact,
	uint16_t offset,
	uint32_t value,
	int width
) {
#ifdef ZERO_HOST_TEST
	if(pci_probe_test_backend && pci_probe_test_backend->write) {
		pci_probe_test_backend->write(
			fact->location.segment,
			fact->location.bus,
			fact->location.device,
			fact->location.function,
			offset,
			value,
			width);
		return;
	}
#endif
	pci_write_config_segment(
		fact->location.segment,
		fact->location.bus,
		fact->location.device,
		fact->location.function,
		offset,
		value,
		width);
}

static uint8_t pci_function_bar_count(const pci_function_fact_t *fact) {
	switch(PCI_HEADER_TYPE(fact->header_type)) {
		case PCI_HEADER_TYPE_NORMAL: return 6;
		case PCI_HEADER_TYPE_BRIDGE: return 2;
		case PCI_HEADER_TYPE_CARDBUS: return 1;
		default: return 0;
	}
}

bool pci_function_bar_is_high_half(
	const pci_function_fact_t *fact,
	const pci_function_runtime_state_t *runtime,
	uint8_t bar_index
) {
	if(!fact || !runtime)
		return false;

	uint8_t bar_count = pci_function_bar_count(fact);
	if(bar_index >= bar_count)
		return false;

	for(uint8_t slot = 0; slot < bar_index;) {
		uint32_t bar = runtime->raw_bars[slot];
		bool is_64bit_low =
			bar != 0 && bar != UINT32_MAX
			&& !PCI_BAR_IS_IO(bar)
			&& PCI_BAR_MMIO_TYPE_VALID(bar)
			&& PCI_BAR_MMIO_IS_64BIT(bar) && slot + 1 < bar_count;

		if(is_64bit_low) {
			if(slot + 1 == bar_index)
				return true;

			slot += 2;
		} else {
			slot++;
		}
	}
	return false;
}

static bool pci_function_probe_bar_info(
	const pci_function_fact_t *fact,
	pci_function_runtime_state_t *runtime,
	uint8_t bar_index,
	pci_bar_info_t *out
) {
	if(!fact || !runtime || !out)
		return false;

	*out = (pci_bar_info_t){0};

	uint8_t bar_count = pci_function_bar_count(fact);
	if(bar_index >= bar_count)
		return false;
	if(pci_function_bar_is_high_half(fact, runtime, bar_index))
		return false;

	bool no_next_bar = bar_index + 1 >= bar_count;

	uint32_t bar_raw_lo = runtime->raw_bars[bar_index];
	uint32_t bar_raw_hi = no_next_bar ? 0 : runtime->raw_bars[bar_index + 1];

	if(bar_raw_lo == 0 || bar_raw_lo == 0xffffffff)
		return false;
	if(!PCI_BAR_IS_IO(bar_raw_lo) && !PCI_BAR_MMIO_TYPE_VALID(bar_raw_lo))
		return false;

	uint16_t off_bar_lo = PCI_CONFIG_BAR0 + bar_index * 4;
	uint16_t off_bar_hi = PCI_CONFIG_BAR0 + (bar_index + 1) * 4;
	uint32_t size_raw_lo = 0;
	uintptr_t size_raw_hi = 0;

	bool is_io = PCI_BAR_IS_IO(bar_raw_lo);
	if(is_io) {
		out->flags |= PCI_BAR_INFO_IO;
	} else {
		if (PCI_BAR_MMIO_IS_PREFETCHABLE(bar_raw_lo))
			out->flags |= PCI_BAR_INFO_MMIO_PREFETCHABLE;

		if (PCI_BAR_MMIO_IS_64BIT(bar_raw_lo)) {
			if(no_next_bar) {
				out->flags = 0;
				return false;
			}

			out->flags |= PCI_BAR_INFO_MMIO_64BITS;
		} else {
			bar_raw_hi = 0;
		}
	}

	//	↑与硬件交互前先做好判断

	out->addr =
		is_io ?
			PCI_BAR_IO_ADDRESS(bar_raw_lo) :
			PCI_BAR_MMIO_ADDRESS(bar_raw_hi, bar_raw_lo);

	uint16_t command_orig = pci_probe_read_config(fact, PCI_CONFIG_COMMAND, 2);
	uint16_t sizing_command =
		command_orig &
			~(PCI_COMMAND_IO_SPACE
			| PCI_COMMAND_MEMORY_SPACE
			| PCI_COMMAND_BUS_MASTER);

	pci_probe_write_config(fact, PCI_CONFIG_COMMAND, sizing_command, 2);

	if(out->flags & PCI_BAR_INFO_MMIO_64BITS) {
		pci_probe_write_config(fact, off_bar_lo, 0xffffffff, 4);
		pci_probe_write_config(fact, off_bar_hi, 0xffffffff, 4);

		size_raw_lo = pci_probe_read_config(fact, off_bar_lo, 4);
		size_raw_hi = pci_probe_read_config(fact, off_bar_hi, 4);

		pci_probe_write_config(fact, off_bar_lo, bar_raw_lo, 4);
		pci_probe_write_config(fact, off_bar_hi, bar_raw_hi, 4);

		out->size = pci_bar_size64(size_raw_hi, size_raw_lo);
	} else {
		pci_probe_write_config(fact, off_bar_lo, 0xffffffff, 4);
		size_raw_lo = pci_probe_read_config(fact, off_bar_lo, 4);
		pci_probe_write_config(fact, off_bar_lo, bar_raw_lo, 4);

		out->size = pci_bar_size32(size_raw_lo, is_io);
	}

	uint32_t attribute_mask = is_io ? PCI_BAR_IO_ATTR_MASK : PCI_BAR_MMIO_ATTR_MASK;
	if((size_raw_lo & attribute_mask) != (bar_raw_lo & attribute_mask))
		out->size = 0;

	pci_probe_write_config(fact, PCI_CONFIG_COMMAND, command_orig, 2);

	return out->size != 0
		&& !(out->size & (out->size - 1))
		&& !(out->addr & (out->size - 1));
}

int pci_function_runtime_state_init(
	pci_function_runtime_state_t *runtime,
	const pci_function_fact_t *fact
) {
	if(!runtime || !fact
		|| fact->location.device > 31
		|| fact->location.function > 7
		|| fact->vendor_id == PCI_VENDOR_INVALID
		|| fact->generation == 0 || fact->incarnation == 0)
		return -EINVAL;

	*runtime = (pci_function_runtime_state_t) {
		.location = fact->location,
		.generation = fact->generation,
		.incarnation = fact->incarnation,
	};
	return 0;
}

bool pci_function_query_bar_info(
	const pci_function_identity_t *identity,
	uint8_t bar_index,
	pci_bar_info_t *out
) {
	if(!out)
		return false;

	*out = (pci_bar_info_t){0};

	pci_function_binding_t binding;
	if(!pci_function_current_binding(identity, &binding))
		return false;
	const pci_function_fact_t *fact = binding.fact;
	pci_function_runtime_state_t *runtime = binding.runtime;

	if(bar_index >= pci_function_bar_count(fact))
		return false;

	uint8_t bit = BIT(bar_index);
	if(runtime->bar_probed_mask & bit) {
		if(!(runtime->bar_valid_mask & bit))
			return false;

		*out = runtime->cached_bar_info[bar_index];
		return true;
	}

	pci_bar_info_t info;
	bool valid = pci_function_probe_bar_info(fact, runtime, bar_index, &info);

	runtime->bar_probed_mask |= bit;
	if(valid) {
		runtime->cached_bar_info[bar_index] = info;
		runtime->bar_valid_mask |= bit;

		if(info.flags & PCI_BAR_INFO_MMIO_64BITS)
			runtime->bar_probed_mask |= BIT(bar_index + 1);

		*out = info;
	}

	return valid;
}

static pci_function_record_t *pci_new_function_record(void) {
	static slub_cache_t *cache = NULL;

	if(!cache) {
		cache = kmalloc_get_cache(sizeof(pci_function_record_t), 0);
	}

	return cache ? slub_allocate(cache) : NULL;
}

static const pci_function_fact_t *pci_topology_find_exact(
	const pci_topology_snapshot_t *view,
	const pci_function_location_t *location
) {
	for(size_t i = 0; i < view->count; i++) {
		const pci_function_fact_t *candidate = &view->functions[i];

		if(pci_function_location_equal(&candidate->location, location))
			return candidate;
	}

	return NULL;
}

int pci_topology_validate(const pci_topology_snapshot_t *view) {
	if(!view
		|| view->generation == 0
		|| view->count > PCI_TOPOLOGY_MAX_FUNCTIONS)
		return -EINVAL;

	for(size_t i = 0; i < view->count; i++) {
		const pci_function_fact_t *function = &view->functions[i];

		if(function->location.device > 31
				|| function->location.function > 7
				|| function->vendor_id == PCI_VENDOR_INVALID
				|| function->generation != view->generation
				|| function->incarnation == 0
				|| !pci_function_bridge_routing_valid(function)
				|| (function->has_parent_bridge
					&& (function->parent_bridge_location.device > 31
						|| function->parent_bridge_location.function > 7)))
			return -EINVAL;

		for(size_t j = 0; j < i; j++) {
			const pci_function_fact_t *other = &view->functions[j];

			if(pci_function_location_equal(&other->location, &function->location))
				return -EEXIST;
			if(PCI_HEADER_TYPE(other->header_type) == PCI_HEADER_TYPE_BRIDGE
					&& PCI_HEADER_TYPE(function->header_type)
						== PCI_HEADER_TYPE_BRIDGE
					&& other->location.segment == function->location.segment
					&& other->bridge_secondary_bus
						== function->bridge_secondary_bus)
				return -EEXIST;
		}

		if(function->has_parent_bridge) {
			const pci_function_fact_t *ancestor = function;
			for(size_t depth = 0; ancestor->has_parent_bridge; depth++) {
				if(depth >= view->count)
					return -ELOOP;

				const pci_function_fact_t *child = ancestor;
				ancestor = pci_topology_find_exact(
					view, &child->parent_bridge_location);

				if(!ancestor
					|| ancestor->generation != view->generation
					|| PCI_HEADER_TYPE(ancestor->header_type) != PCI_HEADER_TYPE_BRIDGE
					|| child->location.segment != ancestor->location.segment
					|| child->location.bus != ancestor->bridge_secondary_bus)
					return -EINVAL;

				if(pci_function_location_equal(
						&ancestor->location, &function->location))
					return -ELOOP;
			}
		}
	}

	return 0;
}

int pci_topology_snapshot_capture(pci_topology_snapshot_t *view) {
	if(!view)
		return -EINVAL;

	memset(view, 0, sizeof(*view));
	view->generation = g_pci_topology_generation;

	list_node_t *node;
	list_for_each(node, &g_pci_functions) {
		if(view->count == PCI_TOPOLOGY_MAX_FUNCTIONS) {
			memset(view, 0, sizeof(*view));
			return -EOVERFLOW;
		}

		pci_function_record_t *record =
			container_of(node, pci_function_record_t, list_node);

		view->functions[view->count++] = record->fact;
	}

	int ret = pci_topology_validate(view);
	if(ret != 0)
		memset(view, 0, sizeof(*view));
	return ret;
}

int pci_topology_resolve_identity(
	const pci_topology_snapshot_t *view,
	const pci_function_identity_t *identity,
	const pci_function_fact_t **out_function
) {
	if(!view || !identity || !out_function
		|| identity->generation == 0 || identity->incarnation == 0)
		return -EINVAL;
	int ret = pci_topology_validate(view);
	if(ret != 0)
		return ret;
	const pci_function_fact_t *function =
		pci_topology_find_exact(view, &identity->location);
	if(!function)
		return -ENODEV;
	pci_function_identity_t current = pci_function_identity_from_fact(function);
	if(!pci_function_identity_equal(identity, &current))
		return -ESTALE;
	*out_function = function;
	return 0;
}

int pci_topology_resolve_by_steps(
	const pci_topology_snapshot_t *view,
	uint16_t segment,
	uint8_t start_bus,
	const pci_topology_resolve_step_t *steps,
	size_t step_count,
	bool target_is_bridge,
	const pci_function_fact_t **out_function
) {
	if(!view || !steps || !out_function
		|| step_count == 0
		|| step_count > PCI_TOPOLOGY_MAX_RESOLVE_STEPS)
		return -EINVAL;

	int ret = pci_topology_validate(view);
	if(ret != 0)
		return ret;

	uint8_t bus = start_bus;
	const pci_function_fact_t *function = NULL;
	const pci_function_fact_t *parent_bridge = NULL;
	for(size_t i = 0; i < step_count; i++) {
		if(steps[i].device > 31 || steps[i].function > 7)
			return -EINVAL;
		pci_function_location_t location = {
			.segment = segment,
			.bus = bus,
			.device = steps[i].device,
			.function = steps[i].function,
		};
		function = pci_topology_find_exact(view, &location);

		if(!function)
			return -ENODEV;
		if(parent_bridge && (!function->has_parent_bridge
				|| !pci_function_location_equal(
					&function->parent_bridge_location,
					&parent_bridge->location)))
			return -ENODEV;

		if(i + 1 == step_count)
			break;

		if(PCI_HEADER_TYPE(function->header_type) != PCI_HEADER_TYPE_BRIDGE
			 || !function->bridge_bus_valid
			 || function->bridge_primary_bus != bus
			 || function->bridge_secondary_bus <= bus
			 || function->bridge_secondary_bus > function->bridge_subordinate_bus)
			return -ENODEV;

		parent_bridge = function;
		bus = function->bridge_secondary_bus;
	}

	if((PCI_HEADER_TYPE(function->header_type) == PCI_HEADER_TYPE_BRIDGE)
		 != target_is_bridge)
		return -ENODEV;

	*out_function = function;
	return 0;
}

bool pci_topology_has_sibling_function(
	const pci_topology_snapshot_t *view,
	const pci_function_fact_t *target
) {
	if(!view || !target)
		return true;
	pci_function_identity_t identity = pci_function_identity_from_fact(target);
	const pci_function_fact_t *current = NULL;
	if(pci_topology_resolve_identity(view, &identity, &current) != 0)
		return true;

	for(size_t i = 0; i < view->count; i++) {
		const pci_function_fact_t *candidate = &view->functions[i];

		if(!pci_function_location_equal(&candidate->location, &current->location)
			&& pci_function_location_same_device(
				&candidate->location, &current->location))
			return true;
	}

	return false;
}

int pci_topology_parent_bridge(
	const pci_topology_snapshot_t *view,
	const pci_function_fact_t *target,
	const pci_function_fact_t **out_parent_bridge
) {
	if(!view || !target || !out_parent_bridge)
		return -EINVAL;

	int ret = pci_topology_validate(view);
	if(ret != 0)
		return ret;
	const pci_function_fact_t *current =
		pci_topology_find_exact(view, &target->location);
	if(!current || current->generation != target->generation
			|| current->incarnation != target->incarnation)
		return -ESTALE;

	if(!current->has_parent_bridge)
		return -ENODEV;

	const pci_function_fact_t *parent =
		pci_topology_find_exact(view, &current->parent_bridge_location);
	if(!parent)
		return -ENODEV;

	*out_parent_bridge = parent;
	return 0;
}

bool pci_topology_is_descendant_of(
	const pci_topology_snapshot_t *view,
	const pci_function_fact_t *target,
	const pci_function_fact_t *bridge
) {
	if(!view || !target || !bridge
		|| pci_function_location_equal(&target->location, &bridge->location)
		|| pci_topology_validate(view) != 0)
		return false;

	const pci_function_fact_t *parent =
		pci_topology_find_exact(view, &target->location);
	const pci_function_fact_t *current_bridge =
		pci_topology_find_exact(view, &bridge->location);
	if(!parent || !current_bridge
			|| parent->generation != target->generation
			|| parent->incarnation != target->incarnation
			|| current_bridge->generation != bridge->generation
			|| current_bridge->incarnation != bridge->incarnation)
		return false;
	for(size_t depth = 0; parent->has_parent_bridge && depth < view->count; depth++) {
		parent = pci_topology_find_exact(view, &parent->parent_bridge_location);

		if(!parent)
			return false;

		if(pci_function_location_equal(
				&parent->location, &current_bridge->location))
			return true;
	}

	return false;
}

struct pci_enumeration_context {
	bool visited[256];
};

static int pci_enumerate_bus_inner(
	const pci_function_location_t *parent_bridge_location,
	uint16_t segment,
	uint8_t bus,
	struct pci_enumeration_context *context
) {
	if(!pci_config_available(segment, bus))
		return -ENODEV;

	if(context->visited[bus]) {
		debug_msg("pci: segment %u bus %u is reachable more than once\n",
							segment,
							bus);
		return -ELOOP;
	}
	context->visited[bus] = true;

	int nr_devices = 0;
	for(int dev = 0; dev < 32; dev++) {
		for(int func = 0; func < 8; func++) {
			uint16_t vendor =
				pci_read_config_segment(
					segment, bus, dev, func,
					PCI_CONFIG_VENDOR, 2);

			if(vendor == PCI_VENDOR_INVALID)
				continue;

			pci_function_record_t *record = pci_new_function_record();
			if(!record)
				return -ENOMEM;

			memset(record, 0, sizeof(*record));

			pci_function_fact_t *pci_dev = &record->fact;
			pci_dev->location = (pci_function_location_t) {
				.segment = segment,
				.bus = bus,
				.device = dev,
				.function = func,
			};
			pci_dev->generation = g_pci_topology_generation;
			pci_dev->incarnation = 1;
			pci_dev->vendor_id = vendor;
			pci_dev->device_id =
				pci_read_config_segment(
					segment, bus, dev, func,
					PCI_CONFIG_DEVICE, 2);
			pci_dev->revision =
				pci_read_config_segment(
					segment, bus, dev, func,
					PCI_CONFIG_REVISION, 1);
			pci_dev->prog_if =
				pci_read_config_segment(
					segment, bus, dev, func,
					PCI_CONFIG_PROG_IF, 1);
			pci_dev->class_code =
					pci_read_config_segment(
						segment, bus, dev, func,
						PCI_CONFIG_CLASS, 1);
			pci_dev->subclass =
				pci_read_config_segment(
					segment, bus, dev, func,
					PCI_CONFIG_SUBCLASS, 1);
			pci_dev->header_type =
				pci_read_config_segment(
					segment, bus, dev, func,
					PCI_CONFIG_HEADER_TYPE, 1);

			if(pci_find_function_record(&pci_dev->location)) {
				slub_free(record);
				return -EEXIST;
			}

			if(parent_bridge_location) {
				pci_dev->has_parent_bridge = true;
				pci_dev->parent_bridge_location = *parent_bridge_location;
			}

			if(pci_function_runtime_state_init(&record->runtime, pci_dev) != 0) {
				slub_free(record);
				return -EINVAL;
			}

			uint8_t bar_count = pci_function_bar_count(pci_dev);
			for(uint8_t i = 0; i < bar_count; i++)
				record->runtime.raw_bars[i] =
					pci_read_config_segment(
						segment, bus, dev, func,
						PCI_CONFIG_BAR0 + i * 4, 4);

			pci_dev->irq_line =
				pci_read_config_segment(
					segment, bus, dev, func,
					PCI_CONFIG_INTR_LINE, 1);
			pci_dev->irq_pin =
				pci_read_config_segment(
					segment, bus, dev, func,
					PCI_CONFIG_INTR_PIN, 1);

			if(PCI_HEADER_TYPE(pci_dev->header_type) == PCI_HEADER_TYPE_BRIDGE) {
				uint8_t primary_bus =
					pci_read_config_segment(
						segment, bus, dev, func,
						PCI_CONFIG_PRIMARY_BUS, 1);
				uint8_t secondary_bus =
					pci_read_config_segment(
						segment, bus, dev, func,
						PCI_CONFIG_SEC_BUS, 1);
				uint8_t subordinate_bus =
						pci_read_config_segment(
							segment, bus, dev, func,
							PCI_CONFIG_SUBORDINATE_BUS, 1);

				if(primary_bus != bus
					|| secondary_bus == bus
					|| secondary_bus > subordinate_bus) {
					debug_msg("pci: invalid bridge buses %u/%u/%u on %04x:%02x:%02x.%x\n",
										primary_bus, secondary_bus, subordinate_bus,
										segment, bus, dev, func);
					slub_free(record);
					return -EINVAL;
				}

				pci_dev->bridge_primary_bus = primary_bus;
				pci_dev->bridge_secondary_bus = secondary_bus;
				pci_dev->bridge_subordinate_bus = subordinate_bus;
				pci_dev->bridge_bus_valid = true;
			}

			list_init(&record->list_node);
			list_append(&g_pci_functions, &record->list_node);
			nr_devices++;

			if(PCI_HEADER_TYPE(pci_dev->header_type) == PCI_HEADER_TYPE_BRIDGE) {
				int child_count =
						pci_enumerate_bus_inner(
							&pci_dev->location, segment,
							pci_dev->bridge_secondary_bus, context);
				if(child_count < 0)
					return child_count;

				nr_devices += child_count;
			}

			if(func == 0 && !PCI_HEADER_TYPE_IS_MULTIFN(pci_dev->header_type))
				break;
		}
	}
	return nr_devices;
}

int pci_enumerate_segment(
	const pci_function_location_t *parent_bridge_location,
	uint16_t segment,
	uint8_t bus
) {
	struct pci_enumeration_context context = {0};
	list_node_t *previous_tail = g_pci_functions.prev;
	int ret = pci_enumerate_bus_inner(
		parent_bridge_location, segment, bus, &context);
	if(ret >= 0)
		return ret;

	list_node_t *node = previous_tail->next;
	while(node != &g_pci_functions) {
		list_node_t *next = node->next;
		pci_function_record_t *record =
			container_of(node, pci_function_record_t, list_node);
		list_remove(node);
		slub_free(record);
		node = next;
	}
	return ret;
}

void pci_topology_init(void) {
	list_init(&g_pci_functions);
	g_pci_topology_generation = 1;

	pci_config_access_init_arch();
}

int pci_function_current_fact(
	const pci_function_location_t *location,
	pci_function_fact_t *out
) {
	if(!location || !out)
		return -EINVAL;
	pci_function_record_t *record = pci_find_function_record(location);
	if(!record)
		return -ENODEV;
	*out = record->fact;
	return 0;
}

int pci_endpoint_quiesce(const pci_topology_snapshot_t *snapshot,
		const pci_config_access_ops_t *ops,
		pci_endpoint_quiesce_receipt_t *receipt) {
	if(!snapshot || !ops || !ops->read || !ops->write || !receipt)
		return -EINVAL;
	memset(receipt, 0, sizeof(*receipt));
	int ret = pci_topology_validate(snapshot);
	if(ret != 0) {
		receipt->first_error = ret;
		return ret;
	}
	for(size_t i = 0; i < snapshot->count; ++i) {
		const pci_function_fact_t *fact = &snapshot->functions[i];
		receipt->functions_checked++;
		if(fact->class_code == 0x06
				|| PCI_HEADER_TYPE(fact->header_type) != PCI_HEADER_TYPE_NORMAL) {
			receipt->non_endpoints_skipped++;
			continue;
		}
		receipt->endpoints_checked++;
		uint32_t raw = ops->read(ops->context, &fact->location,
			PCI_CONFIG_COMMAND, 2);
		if(raw == UINT32_MAX || (raw & 0xffffu) == 0xffffu) {
			receipt->first_error = -EIO;
			return -EIO;
		}
		uint16_t command = (uint16_t)raw;
		if(!(command & PCI_COMMAND_BUS_MASTER))
			continue;
		uint16_t wanted =
			(uint16_t)(command & ~PCI_COMMAND_BUS_MASTER);
		ops->write(ops->context, &fact->location,
			PCI_CONFIG_COMMAND, wanted, 2);
		uint32_t readback = ops->read(ops->context, &fact->location,
			PCI_CONFIG_COMMAND, 2);
		if(readback == UINT32_MAX
				|| (readback & 0xffffu) != wanted) {
			receipt->first_error = -EIO;
			return -EIO;
		}
		receipt->bus_master_cleared++;
	}
	return 0;
}
