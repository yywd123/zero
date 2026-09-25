#include <kernel/device_graph.h>
#include <kernel/device_graph_pci.h>
#include <kernel/device_graph_firmware.h>
#include <kernel/device_graph_catalog.h>

#include "test.h"

bool device_graph_test(void) {
	pci_function_fact_t pci = {
		.location = {.segment = 0, .bus = 0, .device = 4, .function = 0},
		.generation = 9, .incarnation = 1,
		.vendor_id = 0x8086, .device_id = 0x2922,
	};
	device_graph_t graph;
	device_graph_init(&graph, 9);
	device_graph_entity_t *entity = NULL;
	TEST_CHECK(device_graph_add_pci(&graph, &pci, &entity) == 0);
	TEST_CHECK(entity && entity->entity_id == device_graph_pci_entity_id(&pci));
	TEST_CHECK(device_graph_add_pci(&graph, &pci, &entity) == -EEXIST);
	pci_function_fact_t root = pci;
	root.location = (pci_function_location_t) {0};
	device_graph_entity_t *root_entity = NULL;
	TEST_CHECK(device_graph_add_pci(&graph, &root, &root_entity) == 0
		&& root_entity->entity_id != 0
		&& root_entity->entity_id != entity->entity_id);
	pci_function_fact_t maximum = pci;
	maximum.location = (pci_function_location_t) {
		.segment = UINT16_MAX,
		.bus = UINT8_MAX,
		.device = 31,
		.function = 7,
	};
	device_graph_entity_t *maximum_entity = NULL;
	TEST_CHECK(device_graph_add_pci(&graph, &maximum, &maximum_entity) == 0
		&& maximum_entity->entity_id != 0
		&& maximum_entity->entity_id != root_entity->entity_id);

	firmware_pci_relation_t relation = {
		.provider_id = 2, .provider_generation = 3, .provider_key = 4,
		.pci_generation = pci.generation, .pci_incarnation = pci.incarnation,
		.segment = 0, .bus = 0, .device = 4, .function = 0,
		.state = FIRMWARE_RELATION_RESOLVED,
	};
	relation.pci_incarnation++;
	TEST_CHECK(device_graph_attach_firmware(&graph, entity->entity_id,
		&relation) == -ESTALE);
	relation.pci_incarnation--;
	TEST_CHECK(device_graph_attach_firmware(&graph, entity->entity_id,
		&relation) == 0 && entity->has_firmware);
	TEST_CHECK(device_graph_attach_firmware(&graph, entity->entity_id,
		&relation) == -EEXIST);
	TEST_CHECK(device_graph_validate(&graph) == 0);
	uint32_t provider_id = entity->firmware.provider_id;
	entity->firmware.provider_id = 0;
	TEST_CHECK(device_graph_validate(&graph) == -EINVAL);
	entity->firmware.provider_id = provider_id;
	uint64_t root_entity_id = root_entity->entity_id;
	root_entity->entity_id &= ~BIT(63);
	TEST_CHECK(device_graph_validate(&graph) == -EINVAL);
	root_entity->entity_id = root_entity_id;
	root_entity->entity_id ^= UINT64_C(1) << 62;
	TEST_CHECK(device_graph_validate(&graph) == -EINVAL);
	root_entity->entity_id = root_entity_id;

	pci_function_fact_t bridge = pci;
	bridge.location.device = 2;
	bridge.header_type = PCI_HEADER_TYPE_BRIDGE;
	bridge.bridge_primary_bus = 0;
	bridge.bridge_secondary_bus = 1;
	bridge.bridge_subordinate_bus = 1;
	bridge.bridge_bus_valid = true;
	pci_function_fact_t child = pci;
	child.location.bus = 1;
	child.location.device = 3;
	child.has_parent_bridge = true;
	child.parent_bridge_location = bridge.location;
	bridge.generation = 10;
	child.generation = 10;
	pci_topology_snapshot_t snapshot = {
		.functions = {bridge, child}, .count = 2, .generation = 10,
	};
	device_graph_init(&graph, 10);
	TEST_CHECK(device_graph_reconcile_pci(&graph, &snapshot) == 0);
	TEST_CHECK(graph.entity_count == 2 && graph.relation_count == 1
		&& graph.relations[0].type == DEVICE_GRAPH_REL_BUS_PARENT);
	TEST_CHECK(device_graph_reconcile_pci(&graph, &snapshot) == -EINVAL);
	acpi_pci_fact_t firmware = {
		.provider = {.provider_id = 3, .generation = 11},
		.provider_key = 12, .segment = 0, .bus = 1,
		.device = 3, .function = 0, .state = FIRMWARE_FACT_VALID,
	};
	TEST_CHECK(device_graph_attach_acpi_fact(&graph, &firmware) == 0);
	TEST_CHECK(graph.entities[1].has_firmware);
	TEST_CHECK(device_graph_attach_acpi_fact(&graph, &firmware) == -EEXIST);
	device_graph_projection_t projection;
	device_graph_pci_projection_t pci_view;
	TEST_CHECK(device_graph_project_entity(&graph, 1, &projection) == 0
		&& projection.entity_id == graph.entities[1].entity_id
		&& projection.has_firmware);
	TEST_CHECK(device_graph_pci_project(&graph, 1, &pci_view) == 0
		&& pci_view.bus == 1 && pci_view.device == 3);
	/* facet的kind/size校验必须挡住被篡改的块，而不是把它当PCI解释 */
	graph.entities[1].facet.kind = 0xffffU;
	TEST_CHECK(device_graph_pci_project(&graph, 1, &pci_view) == -ENODEV);
	graph.entities[1].facet.kind = 1U;	/* pci.c定义的PCI facet kind */
	graph.entities[1].facet.size = 1U;
	TEST_CHECK(device_graph_pci_project(&graph, 1, &pci_view) == -ENODEV);
	graph.entities[1].facet.size = (uint16_t)sizeof(pci_function_fact_t);
	TEST_CHECK(device_graph_pci_project(&graph, 1, &pci_view) == 0);
	TEST_CHECK(device_graph_project_entity_by_id(&graph,
		projection.entity_id, &projection) == 0);
	TEST_CHECK(device_graph_project_entity_by_id(&graph, UINT64_C(0xdead),
		&projection) == -ENODEV);
	device_discovery_publication_t publication;
	TEST_CHECK(device_graph_catalog_publication(&graph, 1, &publication) == 0
		&& publication.identity.low == graph.entities[1].entity_id
		&& publication.identity.high == (graph.entities[1].entity_id
			^ UINT64_C(0xa5a55a5af0f00f0f))
		&& publication.class_identity.low == DEVICE_GRAPH_CATALOG_CLASS_PCI_SUMMARY_LOW
		&& publication.class_identity.high == DEVICE_GRAPH_CATALOG_CLASS_PCI_SUMMARY_HIGH
		&& publication.generation == graph.generation
		&& publication.resource_count == 0
		&& publication.flags == ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
		&& publication.property_count == 5
		&& publication.properties[0].key
			== ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID
		&& publication.properties[0].value == pci.vendor_id
		&& publication.properties[1].value == pci.device_id
		&& publication.properties[2].value == pci.class_code
		&& publication.properties[3].value == pci.subclass
		&& publication.properties[4].value == pci.prog_if);
	firmware.device = 31;
	TEST_CHECK(device_graph_attach_acpi_fact(&graph, &firmware) == -ENODEV);
	TEST_CHECK(device_graph_advance_generation(&graph, 11) == 0);
	TEST_CHECK(graph.entities[0].state == DEVICE_GRAPH_ENTITY_STALE
		&& device_graph_validate(&graph) == 0);
	TEST_CHECK(device_graph_project_entity(&graph, 0, &projection) == -ESTALE);
	TEST_CHECK(device_graph_catalog_publication(&graph, 0, &publication) == -ESTALE);
	TEST_CHECK(device_graph_catalog_publication(&graph, graph.entity_count,
		&publication) == -EINVAL);
	TEST_CHECK(device_graph_attach_firmware(&graph, entity->entity_id,
		&relation) == -ESTALE);
	pci_function_fact_t replacement = pci;
	replacement.location.device = 9;
	replacement.generation = graph.generation;
	TEST_CHECK(device_graph_add_pci(&graph, &replacement, &entity) == 0
		&& entity->generation == graph.generation
		&& entity->state == DEVICE_GRAPH_ENTITY_LIVE);

	/* core 的存储访问入口：provider 不再直接摸数组，边界必须在这里挡住 */
	TEST_CHECK(device_graph_entity_count(&graph) == graph.entity_count);
	TEST_CHECK(device_graph_entity_count(NULL) == 0);
	TEST_CHECK(device_graph_entity_at(&graph, 0) == &graph.entities[0]);
	TEST_CHECK(device_graph_entity_at(&graph, graph.entity_count) == NULL);
	TEST_CHECK(device_graph_entity_at(NULL, 0) == NULL);
	TEST_CHECK(device_graph_entity_at_mut(&graph, 0) == &graph.entities[0]);
	TEST_CHECK(device_graph_entity_at_mut(&graph, graph.entity_count) == NULL);
	TEST_CHECK(device_graph_relation_count(&graph) == graph.relation_count);
	TEST_CHECK(device_graph_relation_count(NULL) == 0);
	TEST_CHECK(device_graph_relation_at(&graph, graph.relation_count) == NULL);
	TEST_CHECK(device_graph_relation_at(&graph, 0) == &graph.relations[0]);

	/* add_relation：重复边、两端存在性、自环、非法 type、空图 */
	uint64_t source_id = graph.entities[0].entity_id;
	uint64_t target_id = graph.entities[1].entity_id;
	device_graph_relation_t *relation_out = NULL;
	TEST_CHECK(device_graph_add_relation(&graph, source_id, target_id,
		DEVICE_GRAPH_REL_BUS_PARENT, &relation_out) == 0
		&& relation_out && relation_out->generation == graph.generation);
	TEST_CHECK(device_graph_add_relation(&graph, source_id, target_id,
		DEVICE_GRAPH_REL_BUS_PARENT, &relation_out) == -EEXIST);
	TEST_CHECK(device_graph_add_relation(&graph, source_id, target_id,
		DEVICE_GRAPH_REL_FIRMWARE_DESCRIBES, &relation_out) == 0);
	TEST_CHECK(device_graph_add_relation(&graph, source_id, UINT64_C(0xdead),
		DEVICE_GRAPH_REL_BUS_PARENT, &relation_out) == -ENODEV);
	TEST_CHECK(device_graph_add_relation(&graph, source_id, source_id,
		DEVICE_GRAPH_REL_BUS_PARENT, &relation_out) == -EINVAL);
	TEST_CHECK(device_graph_add_relation(&graph, source_id, target_id,
		(device_graph_relation_type_t)99, &relation_out) == -EINVAL);
	TEST_CHECK(device_graph_add_relation(&graph, 0, target_id,
		DEVICE_GRAPH_REL_BUS_PARENT, &relation_out) == -EINVAL);
	TEST_CHECK(device_graph_add_relation(NULL, source_id, target_id,
		DEVICE_GRAPH_REL_BUS_PARENT, &relation_out) == -EINVAL);
	TEST_CHECK(device_graph_validate(&graph) == 0);

	/* firmware attachment 由 core 校验后写入：先查参数、再查重复 */
	device_graph_entity_t *unattached = device_graph_entity_at_mut(&graph, 0);
	TEST_CHECK(unattached && !unattached->has_firmware);
	firmware_attachment_t attachment = {
		.provider_id = 7, .provider_generation = 8, .provider_key = 9,
	};
	TEST_CHECK(device_graph_set_firmware_attachment(unattached,
		&attachment) == 0 && unattached->has_firmware
		&& unattached->firmware.provider_key == 9);
	TEST_CHECK(device_graph_set_firmware_attachment(unattached,
		&attachment) == -EEXIST);
	firmware_attachment_t zeroed = {.provider_id = 0, .provider_generation = 8,
		.provider_key = 9};
	TEST_CHECK(device_graph_set_firmware_attachment(unattached,
		&zeroed) == -EINVAL);
	TEST_CHECK(device_graph_set_firmware_attachment(unattached, NULL) == -EINVAL);
	TEST_CHECK(device_graph_set_firmware_attachment(NULL, &attachment) == -EINVAL);
	TEST_CHECK(device_graph_validate(&graph) == 0);
	return true;
}
