#include <kernel/device_graph_pci.h>

#include <utils/memutils.h>

#include "internal.h"
#include "pci_internal.h"

#define DEVICE_GRAPH_PCI_ENTITY_NAMESPACE BIT(63)

static uint64_t pci_location_entity_id(
		const pci_function_location_t *location) {
	if(!location) return 0;
	return DEVICE_GRAPH_PCI_ENTITY_NAMESPACE
		| ((uint64_t)location->segment << 32)
		| ((uint64_t)location->bus << 24)
		| ((uint64_t)location->device << 8)
		| location->function;
}

uint64_t device_graph_pci_entity_id(const pci_function_fact_t *pci) {
	return pci ? pci_location_entity_id(&pci->location) : 0;
}

static_assert(sizeof(pci_function_fact_t) <= DEVICE_GRAPH_FACET_MAX,
	"PCI function fact exceeds DEVICE_GRAPH_FACET_MAX");

device_graph_facet_t device_graph_pci_make_facet(
		const pci_function_fact_t *pci) {
	device_graph_facet_t facet = {
		.kind = DEVICE_GRAPH_FACET_KIND_PCI,
		.size = (uint16_t)sizeof(*pci),
	};
	memcpy(facet.bytes, pci, sizeof(*pci));
	return facet;
}

const pci_function_fact_t *device_graph_pci_facet(
		const device_graph_entity_t *entity) {
	if(!entity || entity->facet.kind != DEVICE_GRAPH_FACET_KIND_PCI
			|| entity->facet.size != sizeof(pci_function_fact_t))
		return NULL;
	return (const pci_function_fact_t *)entity->facet.bytes;
}

int device_graph_pci_project(const device_graph_t *graph, size_t index,
		device_graph_pci_projection_t *projection) {
	if(!projection) return -EINVAL;
	const device_graph_entity_t *entity = device_graph_entity_at(graph, index);
	if(!entity) return -EINVAL;
	if(entity->state != DEVICE_GRAPH_ENTITY_LIVE
			|| entity->generation != graph->generation)
		return -ESTALE;
	const pci_function_fact_t *pci = device_graph_pci_facet(entity);
	if(!pci) return -ENODEV;
	*projection = (device_graph_pci_projection_t) {
		.segment = pci->location.segment,
		.bus = pci->location.bus,
		.device = pci->location.device,
		.function = pci->location.function,
	};
	return 0;
}

int device_graph_add_pci(device_graph_t *graph,
		const pci_function_fact_t *pci, device_graph_entity_t **out) {
	if(!graph || !pci || !out || graph->generation == 0
			|| pci->generation != graph->generation
			|| pci_function_fact_validate(pci) != 0)
		return -EINVAL;
	uint64_t entity_id = device_graph_pci_entity_id(pci);
	if(entity_id == 0) return -EINVAL;
	device_graph_facet_t facet = device_graph_pci_make_facet(pci);
	return device_graph_add_entity(graph, entity_id, pci->incarnation,
		&facet, out);
}

int device_graph_reconcile_pci(device_graph_t *graph,
		const pci_topology_snapshot_t *snapshot) {
	if(!graph || !snapshot || pci_topology_validate(snapshot) != 0
			|| device_graph_entity_count(graph) != 0
			|| device_graph_relation_count(graph) != 0)
		return -EINVAL;
	for(size_t i = 0; i < snapshot->count; i++) {
		device_graph_entity_t *entity = NULL;
		int ret = device_graph_add_pci(graph, &snapshot->functions[i], &entity);
		if(ret != 0) return ret;
	}
	for(size_t i = 0; i < snapshot->count; i++) {
		const pci_function_fact_t *pci = &snapshot->functions[i];
		if(!pci->has_parent_bridge) continue;
		/* 查重、容量与两端存在性都归 core 的登记入口 —— provider 不再自己扫数组 */
		device_graph_relation_t *relation = NULL;
		int ret = device_graph_add_relation(graph,
			device_graph_pci_entity_id(pci),
			pci_location_entity_id(&pci->parent_bridge_location),
			DEVICE_GRAPH_REL_BUS_PARENT, &relation);
		if(ret != 0) return ret;
	}
	return device_graph_validate(graph);
}
