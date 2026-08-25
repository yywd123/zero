#include <kernel/firmware/fact.h>
#include <kernel/firmware/relation.h>
#include <drv/pci.h>

#include "test.h"

bool firmware_fact_test(void) {
	acpi_pci_observation_t observation = {
		.provider = {.provider_id = 1, .generation = 7},
		.namespace_key = 0x1234,
		.segment = 2,
		.bus = 3,
		.device = 4,
		.function = 1,
		.state = ACPI_PCI_OBSERVATION_PRESENT
			| ACPI_PCI_OBSERVATION_ENABLED
			| ACPI_PCI_OBSERVATION_FUNCTIONING,
	};
	acpi_pci_fact_t fact;
	TEST_CHECK(acpi_pci_fact_from_observation(&observation, &fact) == 0);
	TEST_CHECK(fact.provider_key == observation.namespace_key
		&& fact.segment == 2 && fact.device == 4 && fact.function == 1
		&& fact.state == FIRMWARE_FACT_VALID);
	observation.device = 32;
	TEST_CHECK(acpi_pci_fact_from_observation(&observation, &fact) == -EINVAL);

	pci_function_fact_t pci = {
		.location = {.segment = 2, .bus = 3, .device = 4, .function = 1},
		.generation = 1, .incarnation = 1,
		.vendor_id = 0x8086,
	};
	TEST_CHECK(pci_function_fact_validate(&pci) == 0);
	pci_function_fact_t bridge = pci;
	bridge.header_type = PCI_HEADER_TYPE_BRIDGE;
	TEST_CHECK(pci_function_fact_validate(&bridge) == -EINVAL);
	bridge.bridge_primary_bus = bridge.location.bus;
	bridge.bridge_secondary_bus = bridge.location.bus + 1;
	bridge.bridge_subordinate_bus = bridge.bridge_secondary_bus;
	bridge.bridge_bus_valid = true;
	TEST_CHECK(pci_function_fact_validate(&bridge) == 0);
	bridge.bridge_primary_bus++;
	TEST_CHECK(pci_function_fact_validate(&bridge) == -EINVAL);
	firmware_pci_relation_t relation;
	TEST_CHECK(firmware_pci_relation_from_facts(&fact, &pci, &relation) == 0
		&& relation.state == FIRMWARE_RELATION_RESOLVED
		&& relation.pci_generation == pci.generation
		&& relation.pci_incarnation == pci.incarnation);
	pci.location.bus = 4;
	TEST_CHECK(firmware_pci_relation_from_facts(&fact, &pci, &relation) == 0
		&& relation.state == FIRMWARE_RELATION_UNRESOLVED);
	pci.location.bus = 3;
	pci.has_parent_bridge = true;
	pci.parent_bridge_location.device = 32;
	TEST_CHECK(pci_function_fact_validate(&pci) == -EINVAL);
	pci.has_parent_bridge = false;
	pci.vendor_id = PCI_VENDOR_INVALID;
	TEST_CHECK(pci_function_fact_validate(&pci) == -EINVAL);

	relation = (firmware_pci_relation_t) {
		.provider_id = 1, .provider_generation = 7, .provider_key = 0x1234,
		.pci_generation = 1, .pci_incarnation = 1,
		.segment = 2, .bus = 3, .device = 4, .function = 1,
		.state = FIRMWARE_RELATION_RESOLVED,
	};
	TEST_CHECK(firmware_pci_relation_validate(&relation) == 0);
	relation.provider_generation = 0;
	TEST_CHECK(firmware_pci_relation_validate(&relation) == -EINVAL);
	return true;
}
