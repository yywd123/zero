#include <kernel/firmware/relation.h>

int firmware_pci_relation_from_facts(const acpi_pci_fact_t *firmware,
		const pci_function_fact_t *pci, firmware_pci_relation_t *relation) {
	if(!firmware || !pci || !relation || firmware->provider_key == 0
			|| firmware->provider.provider_id == 0
			|| firmware->provider.generation == 0
			|| firmware->state != FIRMWARE_FACT_VALID
			|| pci_function_fact_validate(pci) != 0)
		return -EINVAL;
	*relation = (firmware_pci_relation_t) {
		.provider_id = firmware->provider.provider_id,
		.provider_generation = firmware->provider.generation,
		.provider_key = firmware->provider_key,
		.pci_generation = pci->generation,
		.pci_incarnation = pci->incarnation,
		.segment = firmware->segment,
		.bus = firmware->bus,
		.device = firmware->device,
		.function = firmware->function,
		.state = firmware->segment == pci->location.segment
			&& firmware->bus == pci->location.bus
			&& firmware->device == pci->location.device
			&& firmware->function == pci->location.function
			? FIRMWARE_RELATION_RESOLVED : FIRMWARE_RELATION_UNRESOLVED,
	};
	return 0;
}

int firmware_pci_relation_validate(const firmware_pci_relation_t *relation) {
	if(!relation || relation->provider_id == 0
			|| relation->provider_generation == 0
			|| relation->provider_key == 0
			|| relation->pci_generation == 0
			|| relation->pci_incarnation == 0
			|| relation->device > 31 || relation->function > 7
			|| relation->state > FIRMWARE_RELATION_STALE)
		return -EINVAL;
	return 0;
}
