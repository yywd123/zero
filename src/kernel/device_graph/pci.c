#include <kernel/device_graph.h>

#include "internal.h"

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

int device_graph_add_pci(device_graph_t *graph,
		const pci_function_fact_t *pci, device_graph_entity_t **out) {
	if(!graph || !pci || !out || graph->generation == 0
			|| pci->generation != graph->generation
			|| pci_function_fact_validate(pci) != 0)
		return -EINVAL;
	uint64_t entity_id = device_graph_pci_entity_id(pci);
	if(entity_id == 0 || device_graph_find_entity(graph, entity_id))
		return -EEXIST;
	if(graph->entity_count == DEVICE_GRAPH_MAX_ENTITIES) return -EOVERFLOW;
	device_graph_entity_t *entity = &graph->entities[graph->entity_count++];
	*entity = (device_graph_entity_t) {
		.entity_id = entity_id,
		.incarnation = pci->incarnation,
		.generation = graph->generation,
		.state = DEVICE_GRAPH_ENTITY_LIVE,
		.pci = *pci,
	};
	*out = entity;
	return 0;
}

int device_graph_reconcile_pci(device_graph_t *graph,
		const pci_topology_snapshot_t *snapshot) {
	if(!graph || !snapshot || pci_topology_validate(snapshot) != 0
			|| graph->entity_count != 0 || graph->relation_count != 0)
		return -EINVAL;
	for(size_t i = 0; i < snapshot->count; i++) {
		device_graph_entity_t *entity = NULL;
		int ret = device_graph_add_pci(graph, &snapshot->functions[i], &entity);
		if(ret != 0) return ret;
	}
	for(size_t i = 0; i < snapshot->count; i++) {
		const pci_function_fact_t *pci = &snapshot->functions[i];
		if(!pci->has_parent_bridge) continue;
		if(graph->relation_count == DEVICE_GRAPH_MAX_RELATIONS) return -EOVERFLOW;
		uint64_t source = device_graph_pci_entity_id(pci);
		uint64_t target = pci_location_entity_id(&pci->parent_bridge_location);
		if(source == target || !device_graph_find_entity(graph, target))
			return -ENODEV;
		for(size_t j = 0; j < graph->relation_count; j++)
			if(graph->relations[j].source_entity == source
					&& graph->relations[j].target_entity == target
					&& graph->relations[j].type == DEVICE_GRAPH_REL_BUS_PARENT)
				return -EEXIST;
		graph->relations[graph->relation_count++] = (device_graph_relation_t) {
			.source_entity = source,
			.target_entity = target,
			.type = DEVICE_GRAPH_REL_BUS_PARENT,
			.generation = graph->generation,
		};
	}
	return device_graph_validate(graph);
}
