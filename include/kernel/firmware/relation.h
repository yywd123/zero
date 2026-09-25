#pragma once

#include <kernel/firmware/fact.h>
#include <drv/pci.h>

typedef enum firmware_relation_state {
	FIRMWARE_RELATION_RESOLVED = 0,
	FIRMWARE_RELATION_UNRESOLVED,
	FIRMWARE_RELATION_REJECTED,
	FIRMWARE_RELATION_STALE,
} firmware_relation_state_t;

typedef struct firmware_pci_relation {
	uint32_t provider_id;
	uint64_t provider_generation;
	uint64_t provider_key;
	uint64_t pci_generation;
	uint64_t pci_incarnation;
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	firmware_relation_state_t state;
} firmware_pci_relation_t;

int firmware_pci_relation_from_facts(const acpi_pci_fact_t *firmware,
	const pci_function_fact_t *pci, firmware_pci_relation_t *relation);
int firmware_pci_relation_validate(const firmware_pci_relation_t *relation);
