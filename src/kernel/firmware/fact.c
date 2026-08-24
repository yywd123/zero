#include <kernel/firmware/fact.h>

int acpi_pci_fact_from_observation(const acpi_pci_observation_t *observation,
	acpi_pci_fact_t *fact) {
	if(!observation || !fact || observation->provider.provider_id == 0
			|| observation->provider.generation == 0
			|| observation->namespace_key == 0
			|| observation->device > 31 || observation->function > 7
			|| (observation->state & (ACPI_PCI_OBSERVATION_PRESENT
				| ACPI_PCI_OBSERVATION_ENABLED
				| ACPI_PCI_OBSERVATION_FUNCTIONING))
				!= (ACPI_PCI_OBSERVATION_PRESENT
				| ACPI_PCI_OBSERVATION_ENABLED
				| ACPI_PCI_OBSERVATION_FUNCTIONING))
		return -EINVAL;
	*fact = (acpi_pci_fact_t) {
		.provider = observation->provider,
		.provider_key = observation->namespace_key,
		.segment = observation->segment,
		.bus = observation->bus,
		.device = observation->device,
		.function = observation->function,
		.state = FIRMWARE_FACT_VALID,
	};
	return 0;
}

int pci_function_fact_validate(const pci_function_fact_t *fact) {
	if(!fact || fact->location.device > 31 || fact->location.function > 7
			|| fact->generation == 0 || fact->incarnation == 0
			|| fact->vendor_id == PCI_VENDOR_INVALID
			|| !pci_function_bridge_routing_valid(fact)
			|| (fact->has_parent_bridge
				&& (fact->parent_bridge_location.device > 31
					|| fact->parent_bridge_location.function > 7)))
		return -EINVAL;
	return 0;
}
