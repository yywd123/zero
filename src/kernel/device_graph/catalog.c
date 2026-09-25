#include <kernel/device_graph_catalog.h>

#include "internal.h"
#include "pci_internal.h"

static zero_experimental_device_identity_t catalog_identity(uint64_t entity_id) {
	return (zero_experimental_device_identity_t) {
		.low = entity_id,
		.high = entity_id ^ UINT64_C(0xa5a55a5af0f00f0f),
	};
}

int device_graph_catalog_publication(const device_graph_t *graph, size_t index,
		device_discovery_publication_t *publication) {
	if(!graph || !publication) return -EINVAL;
	device_graph_projection_t projection;
	int ret = device_graph_project_entity(graph, index, &projection);
	if(ret != 0) return ret;
	const pci_function_fact_t *pci =
		device_graph_pci_facet(device_graph_entity_at(graph, index));
	if(!pci) return -ENODEV;
	*publication = (device_discovery_publication_t) {
		.identity = catalog_identity(projection.entity_id),
		.class_identity = {
			.low = DEVICE_GRAPH_CATALOG_CLASS_PCI_SUMMARY_LOW,
			.high = DEVICE_GRAPH_CATALOG_CLASS_PCI_SUMMARY_HIGH,
		},
		.generation = projection.generation,
		.flags = ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT,
		.property_count = 5,
	};
	publication->properties[0] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID,
		.value = pci->vendor_id,
	};
	publication->properties[1] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID,
		.value = pci->device_id,
	};
	publication->properties[2] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_CLASS,
		.value = pci->class_code,
	};
	publication->properties[3] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_SUBCLASS,
		.value = pci->subclass,
	};
	publication->properties[4] = (device_discovery_property_t) {
		.namespace_id = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI,
		.key = ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_PROG_IF,
		.value = pci->prog_if,
	};
	return 0;
}
