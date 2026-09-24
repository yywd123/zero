#include <kernel/device_graph.h>

#include "internal.h"
#include "pci_internal.h"

int device_graph_validate(const device_graph_t *graph) {
	if(!graph || graph->generation == 0
			|| graph->entity_count > DEVICE_GRAPH_MAX_ENTITIES
			|| graph->relation_count > DEVICE_GRAPH_MAX_RELATIONS)
		return -EINVAL;
	for(size_t i = 0; i < graph->entity_count; i++) {
		const device_graph_entity_t *entity = &graph->entities[i];
		const pci_function_fact_t *pci = device_graph_pci_facet(entity);
		if(!pci || entity->entity_id != device_graph_pci_entity_id(pci)
				|| (entity->state == DEVICE_GRAPH_ENTITY_LIVE
					&& entity->generation != graph->generation)
				|| (entity->state == DEVICE_GRAPH_ENTITY_STALE
					&& entity->generation >= graph->generation)
				|| entity->state > DEVICE_GRAPH_ENTITY_STALE
				|| pci->generation != entity->generation
				|| pci->incarnation != entity->incarnation
				|| (entity->has_firmware
					&& (entity->firmware.provider_id == 0
						|| entity->firmware.provider_generation == 0
						|| entity->firmware.provider_key == 0))
				|| pci_function_fact_validate(pci) != 0)
			return -EINVAL;
		for(size_t j = 0; j < i; j++)
			if(graph->entities[j].entity_id == entity->entity_id)
				return -EEXIST;
	}
	for(size_t i = 0; i < graph->relation_count; i++) {
		const device_graph_relation_t *relation = &graph->relations[i];
		if(!device_graph_find_entity_const(graph, relation->source_entity)
				|| !device_graph_find_entity_const(graph,
					relation->target_entity)
				|| relation->source_entity == relation->target_entity
				|| relation->generation == 0
				|| relation->generation > graph->generation
				|| relation->type > DEVICE_GRAPH_REL_FIRMWARE_DESCRIBES)
			return -EINVAL;
	}
	return 0;
}
