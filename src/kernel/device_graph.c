#include <kernel/device_graph.h>

#include <utils/memutils.h>

#define DEVICE_GRAPH_PCI_ENTITY_NAMESPACE BIT(63)

static device_graph_entity_t *find_entity(device_graph_t *graph,
		uint64_t entity_id) {
	for(size_t i = 0; i < graph->entity_count; i++)
		if(graph->entities[i].entity_id == entity_id)
			return &graph->entities[i];
	return NULL;
}

static const device_graph_entity_t *find_entity_const(
		const device_graph_t *graph, uint64_t entity_id) {
	for(size_t i = 0; i < graph->entity_count; i++)
		if(graph->entities[i].entity_id == entity_id)
			return &graph->entities[i];
	return NULL;
}

static device_graph_entity_t *find_pci_entity(device_graph_t *graph,
		const acpi_pci_fact_t *firmware) {
	for(size_t i = 0; i < graph->entity_count; i++) {
		device_graph_entity_t *entity = &graph->entities[i];
		if(entity->pci.location.segment == firmware->segment
				&& entity->pci.location.bus == firmware->bus
				&& entity->pci.location.device == firmware->device
				&& entity->pci.location.function == firmware->function)
			return entity;
	}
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
	if(entity_id == 0 || find_entity(graph, entity_id)) return -EEXIST;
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

int device_graph_attach_firmware(device_graph_t *graph,
		uint64_t entity_id, const firmware_pci_relation_t *relation) {
	if(!graph || !relation || relation->state != FIRMWARE_RELATION_RESOLVED
			|| relation->provider_generation == 0
			|| firmware_pci_relation_validate(relation) != 0)
		return -EINVAL;
	device_graph_entity_t *entity = find_entity(graph, entity_id);
	if(!entity || entity->state != DEVICE_GRAPH_ENTITY_LIVE
			|| entity->generation != graph->generation
			|| entity->generation != relation->pci_generation
			|| entity->incarnation != relation->pci_incarnation
			|| entity->pci.location.segment != relation->segment
			|| entity->pci.location.bus != relation->bus
			|| entity->pci.location.device != relation->device
			|| entity->pci.location.function != relation->function)
		return -ESTALE;
	if(entity->has_firmware) return -EEXIST;
	entity->has_firmware = true;
	entity->firmware = (firmware_attachment_t) {
		.provider_id = relation->provider_id,
		.provider_generation = relation->provider_generation,
		.provider_key = relation->provider_key,
	};
	return 0;
}

int device_graph_attach_acpi_fact(device_graph_t *graph,
		const acpi_pci_fact_t *firmware) {
	if(!graph || !firmware || firmware->state != FIRMWARE_FACT_VALID)
		return -EINVAL;
	device_graph_entity_t *entity = find_pci_entity(graph, firmware);
	if(!entity) return -ENODEV;
	firmware_pci_relation_t relation;
	pci_function_fact_t pci = entity->pci;
	int ret = firmware_pci_relation_from_facts(firmware, &pci, &relation);
	if(ret != 0 || relation.state != FIRMWARE_RELATION_RESOLVED)
		return -ENODEV;
	return device_graph_attach_firmware(graph, entity->entity_id, &relation);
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
		if(source == target || !find_entity(graph, target)) return -ENODEV;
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

int device_graph_validate(const device_graph_t *graph) {
	if(!graph || graph->generation == 0
			|| graph->entity_count > DEVICE_GRAPH_MAX_ENTITIES
			|| graph->relation_count > DEVICE_GRAPH_MAX_RELATIONS)
		return -EINVAL;
	for(size_t i = 0; i < graph->entity_count; i++) {
		const device_graph_entity_t *entity = &graph->entities[i];
		if(entity->entity_id != device_graph_pci_entity_id(&entity->pci)
				|| (entity->state == DEVICE_GRAPH_ENTITY_LIVE
					&& entity->generation != graph->generation)
				|| (entity->state == DEVICE_GRAPH_ENTITY_STALE
					&& entity->generation >= graph->generation)
				|| entity->state > DEVICE_GRAPH_ENTITY_STALE
				|| entity->pci.generation != entity->generation
				|| entity->pci.incarnation != entity->incarnation
				|| (entity->has_firmware
					&& (entity->firmware.provider_id == 0
						|| entity->firmware.provider_generation == 0
						|| entity->firmware.provider_key == 0))
				|| pci_function_fact_validate(&entity->pci) != 0)
			return -EINVAL;
		for(size_t j = 0; j < i; j++)
			if(graph->entities[j].entity_id == entity->entity_id)
				return -EEXIST;
	}
	for(size_t i = 0; i < graph->relation_count; i++) {
		const device_graph_relation_t *relation = &graph->relations[i];
		if(!find_entity_const(graph, relation->source_entity)
				|| !find_entity_const(graph, relation->target_entity)
				|| relation->source_entity == relation->target_entity
				|| relation->generation == 0
				|| relation->generation > graph->generation
				|| relation->type > DEVICE_GRAPH_REL_FIRMWARE_DESCRIBES)
			return -EINVAL;
	}
	return 0;
}
