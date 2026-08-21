#pragma once

#include <kernel/firmware/observation.h>
#include <drv/pci.h>

typedef enum firmware_fact_state {
	FIRMWARE_FACT_VALID = 0,
	FIRMWARE_FACT_UNRESOLVED,
	FIRMWARE_FACT_REJECTED,
	FIRMWARE_FACT_STALE,
} firmware_fact_state_t;

typedef struct acpi_pci_fact {
	firmware_provider_ref_t provider;
	uint64_t provider_key;
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	firmware_fact_state_t state;
} acpi_pci_fact_t;

int acpi_pci_fact_from_observation(const acpi_pci_observation_t *observation,
	acpi_pci_fact_t *fact);
int pci_function_fact_validate(const pci_function_fact_t *fact);
