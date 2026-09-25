#include <kernel/device_graph.h>
#include <kernel/device_graph_firmware.h>

#include "internal.h"
#include "pci_internal.h"

static device_graph_entity_t *find_pci_entity(device_graph_t *graph,
		const acpi_pci_fact_t *firmware) {
	for(size_t i = 0; i < device_graph_entity_count(graph); i++) {
		device_graph_entity_t *entity = device_graph_entity_at_mut(graph, i);
		const pci_function_fact_t *pci = device_graph_pci_facet(entity);
		if(pci && pci->location.segment == firmware->segment
				&& pci->location.bus == firmware->bus
				&& pci->location.device == firmware->device
				&& pci->location.function == firmware->function)
			return entity;
	}
	return NULL;
}

int device_graph_attach_firmware(device_graph_t *graph,
		uint64_t entity_id, const firmware_pci_relation_t *relation) {
	if(!graph || !relation || relation->state != FIRMWARE_RELATION_RESOLVED
			|| relation->provider_generation == 0
			|| firmware_pci_relation_validate(relation) != 0)
		return -EINVAL;
	device_graph_entity_t *entity = device_graph_find_entity(graph, entity_id);
	const pci_function_fact_t *pci =
		entity ? device_graph_pci_facet(entity) : NULL;
	if(!entity || !pci || entity->state != DEVICE_GRAPH_ENTITY_LIVE
			|| entity->generation != graph->generation
			|| entity->generation != relation->pci_generation
			|| entity->incarnation != relation->pci_incarnation
			|| pci->location.segment != relation->segment
			|| pci->location.bus != relation->bus
			|| pci->location.device != relation->device
			|| pci->location.function != relation->function)
		return -ESTALE;
	firmware_attachment_t attachment = {
		.provider_id = relation->provider_id,
		.provider_generation = relation->provider_generation,
		.provider_key = relation->provider_key,
	};
	return device_graph_set_firmware_attachment(entity, &attachment);
}

int device_graph_attach_acpi_fact(device_graph_t *graph,
		const acpi_pci_fact_t *firmware) {
	if(!graph || !firmware || firmware->state != FIRMWARE_FACT_VALID)
		return -EINVAL;
	device_graph_entity_t *entity =
		find_pci_entity(graph, firmware);
	if(!entity) return -ENODEV;
	firmware_pci_relation_t relation;
	const pci_function_fact_t *pci = device_graph_pci_facet(entity);
	if(!pci) return -ENODEV;
	int ret = firmware_pci_relation_from_facts(firmware, pci, &relation);
	if(ret != 0 || relation.state != FIRMWARE_RELATION_RESOLVED)
		return -ENODEV;
	return device_graph_attach_firmware(graph, entity->entity_id, &relation);
}
