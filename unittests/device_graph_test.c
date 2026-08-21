#include <kernel/device_graph.h>

#include "test.h"

bool device_graph_test(void) {
	pci_function_fact_t pci = {
		.segment = 0, .bus = 0, .dev = 4, .func = 0,
		.vendor_id = 0x8086, .device_id = 0x2922,
	};
	device_graph_t graph;
	device_graph_init(&graph, 9);
	device_graph_entity_t *entity = NULL;
	TEST_CHECK(device_graph_add_pci(&graph, &pci, &entity) == 0);
	TEST_CHECK(entity && entity->entity_id == device_graph_pci_entity_id(&pci));
	TEST_CHECK(device_graph_add_pci(&graph, &pci, &entity) == -EEXIST);

	firmware_pci_relation_t relation = {
		.provider_id = 2, .provider_generation = 3, .provider_key = 4,
		.segment = 0, .bus = 0, .device = 4, .function = 0,
		.state = FIRMWARE_RELATION_RESOLVED,
	};
	TEST_CHECK(device_graph_attach_firmware(&graph, entity->entity_id,
		&relation) == 0 && entity->has_firmware);
	TEST_CHECK(device_graph_attach_firmware(&graph, entity->entity_id,
		&relation) == -EEXIST);
	TEST_CHECK(device_graph_validate(&graph) == 0);
	return true;
}
