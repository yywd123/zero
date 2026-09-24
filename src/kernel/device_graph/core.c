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

int device_graph_add_entity(device_graph_t *graph, uint64_t entity_id,
		uint64_t incarnation, const device_graph_facet_t *facet,
		device_graph_entity_t **out) {
	if(!graph || !facet || !out || graph->generation == 0
			|| entity_id == 0 || facet->kind == 0 || facet->size == 0
			|| facet->size > DEVICE_GRAPH_FACET_MAX)
		return -EINVAL;
	if(device_graph_find_entity(graph, entity_id)) return -EEXIST;
	if(graph->entity_count == DEVICE_GRAPH_MAX_ENTITIES) return -EOVERFLOW;
	device_graph_entity_t *entity = &graph->entities[graph->entity_count++];
	*entity = (device_graph_entity_t) {
		.entity_id = entity_id,
		.incarnation = incarnation,
		.generation = graph->generation,
		.state = DEVICE_GRAPH_ENTITY_LIVE,
		.facet = *facet,
	};
	*out = entity;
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
