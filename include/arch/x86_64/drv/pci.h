#pragma once

#define PCI_TOPOLOGY_MAX_DEVICES 256U
#define PCI_TOPOLOGY_MAX_PATH 8U

typedef struct pci_topology_path_element {
	uint8_t device;
	uint8_t function;
} pci_topology_path_element_t;

typedef struct pci_topology_view {
	const pci_function_fact_t *devices[PCI_TOPOLOGY_MAX_DEVICES];
	size_t count;
} pci_topology_view_t;

int pci_topology_snapshot(pci_topology_view_t *view);
int pci_topology_validate(const pci_topology_view_t *view);
int pci_topology_resolve_path(const pci_topology_view_t *view,
	uint16_t segment, uint8_t start_bus,
	const pci_topology_path_element_t *path, size_t path_count,
	bool bridge_target, const pci_function_fact_t **out_device);
bool pci_topology_has_sibling_function(const pci_topology_view_t *view,
	const pci_function_fact_t *target);
bool pci_topology_is_descendant(const pci_function_fact_t *target,
	const pci_function_fact_t *bridge);
