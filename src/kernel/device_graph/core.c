#include <kernel/device_graph.h>

#include <utils/memutils.h>

#include "internal.h"

device_graph_entity_t *device_graph_find_entity(device_graph_t *graph,
		uint64_t entity_id) {
	for(size_t i = 0; i < graph->entity_count; i++)
		if(graph->entities[i].entity_id == entity_id)
			return &graph->entities[i];
	return NULL;
}

const device_graph_entity_t *device_graph_find_entity_const(
		const device_graph_t *graph, uint64_t entity_id) {
	for(size_t i = 0; i < graph->entity_count; i++)
		if(graph->entities[i].entity_id == entity_id)
			return &graph->entities[i];
	return NULL;
}

void device_graph_init(device_graph_t *graph, uint64_t generation) {
	if(!graph) return;
	memset(graph, 0, sizeof(*graph));
	graph->generation = generation;
}

int device_graph_advance_generation(device_graph_t *graph, uint64_t generation) {
	if(!graph || graph->generation == 0 || generation <= graph->generation)
		return -EINVAL;
	for(size_t i = 0; i < graph->entity_count; i++)
		if(graph->entities[i].state == DEVICE_GRAPH_ENTITY_LIVE)
			graph->entities[i].state = DEVICE_GRAPH_ENTITY_STALE;
	graph->generation = generation;
	return 0;
}

int device_graph_project_entity(const device_graph_t *graph, size_t index,
		device_graph_projection_t *projection) {
	if(!graph || !projection || index >= graph->entity_count)
		return -EINVAL;
	const device_graph_entity_t *entity = &graph->entities[index];
	if(entity->state != DEVICE_GRAPH_ENTITY_LIVE
			|| entity->generation != graph->generation)
		return -ESTALE;
	*projection = (device_graph_projection_t) {
		.entity_id = entity->entity_id,
		.incarnation = entity->incarnation,
		.generation = entity->generation,
		.state = entity->state,
		.segment = entity->pci.location.segment,
		.bus = entity->pci.location.bus,
		.device = entity->pci.location.device,
		.function = entity->pci.location.function,
		.has_firmware = entity->has_firmware,
	};
	return 0;
}

int device_graph_project_entity_by_id(const device_graph_t *graph,
		uint64_t entity_id, device_graph_projection_t *projection) {
	if(!graph || entity_id == 0 || !projection) return -EINVAL;
	for(size_t i = 0; i < graph->entity_count; i++)
		if(graph->entities[i].entity_id == entity_id)
			return device_graph_project_entity(graph, i, projection);
	return -ENODEV;
}
