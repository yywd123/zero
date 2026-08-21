#pragma once

typedef struct firmware_provider_ref {
	uint32_t provider_id;
	uint64_t generation;
} firmware_provider_ref_t;

enum {
	FIRMWARE_PROVIDER_ACPI = 1,
};

typedef struct acpi_pci_observation {
	firmware_provider_ref_t provider;
	uint64_t namespace_key;
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	uint8_t state;
} acpi_pci_observation_t;

enum {
	ACPI_PCI_OBSERVATION_PRESENT = BIT(0),
	ACPI_PCI_OBSERVATION_ENABLED = BIT(1),
	ACPI_PCI_OBSERVATION_FUNCTIONING = BIT(2),
};
