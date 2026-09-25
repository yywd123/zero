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

size_t device_graph_entity_count(const device_graph_t *graph) {
	return graph ? graph->entity_count : 0;
}

const device_graph_entity_t *device_graph_entity_at(const device_graph_t *graph,
		size_t index) {
	if(!graph || index >= graph->entity_count) return NULL;
	return &graph->entities[index];
}

device_graph_entity_t *device_graph_entity_at_mut(device_graph_t *graph,
		size_t index) {
	if(!graph || index >= graph->entity_count) return NULL;
	return &graph->entities[index];
}

size_t device_graph_relation_count(const device_graph_t *graph) {
	return graph ? graph->relation_count : 0;
}

const device_graph_relation_t *device_graph_relation_at(const device_graph_t *graph,
		size_t index) {
	if(!graph || index >= graph->relation_count) return NULL;
	return &graph->relations[index];
}

int device_graph_add_relation(device_graph_t *graph, uint64_t source_entity,
		uint64_t target_entity, device_graph_relation_type_t type,
		device_graph_relation_t **out) {
	if(!graph || !out || graph->generation == 0
			|| source_entity == 0 || target_entity == 0
			|| source_entity == target_entity)
		return -EINVAL;
	if(type > DEVICE_GRAPH_REL_FIRMWARE_DESCRIBES) return -EINVAL;
	if(!device_graph_find_entity_const(graph, source_entity)
			|| !device_graph_find_entity_const(graph, target_entity))
		return -ENODEV;
	for(size_t i = 0; i < graph->relation_count; i++)
		if(graph->relations[i].source_entity == source_entity
				&& graph->relations[i].target_entity == target_entity
				&& graph->relations[i].type == type)
			return -EEXIST;
	if(graph->relation_count == DEVICE_GRAPH_MAX_RELATIONS) return -EOVERFLOW;
	device_graph_relation_t *relation = &graph->relations[graph->relation_count++];
	*relation = (device_graph_relation_t) {
		.source_entity = source_entity,
		.target_entity = target_entity,
		.type = type,
		.generation = graph->generation,
	};
	*out = relation;
	return 0;
}

int device_graph_set_firmware_attachment(device_graph_entity_t *entity,
		const firmware_attachment_t *attachment) {
	if(!entity || !attachment
			|| attachment->provider_id == 0
			|| attachment->provider_generation == 0
			|| attachment->provider_key == 0)
		return -EINVAL;
	if(entity->has_firmware) return -EEXIST;
	entity->has_firmware = true;
	entity->firmware = *attachment;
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
