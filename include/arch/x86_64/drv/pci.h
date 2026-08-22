#pragma once

#define PCI_TOPOLOGY_MAX_FUNCTIONS 256U
#define PCI_TOPOLOGY_MAX_RESOLVE_STEPS 8U

typedef struct pci_function_fact pci_function_fact_t;

typedef struct pci_topology_resolve_step {
	uint8_t device;
	uint8_t function;
} pci_topology_resolve_step_t;

typedef struct pci_topology_view {
	const pci_function_fact_t *functions[PCI_TOPOLOGY_MAX_FUNCTIONS];
	size_t count;
	uint64_t generation;
} pci_topology_view_t;

int pci_topology_snapshot(pci_topology_view_t *view);

int pci_topology_validate(const pci_topology_view_t *view);

int pci_topology_resolve_by_steps(
	const pci_topology_view_t *view,
	uint16_t segment, uint8_t start_bus,
	const pci_topology_resolve_step_t *steps, size_t step_count,
	bool target_is_bridge, const pci_function_fact_t **out_function);

bool pci_topology_has_sibling_function(
	const pci_topology_view_t *view,
	const pci_function_fact_t *target);

int pci_topology_parent_bridge(
	const pci_topology_view_t *view,
	const pci_function_fact_t *target,
	const pci_function_fact_t **out_parent_bridge);

bool pci_topology_is_descendant_of(
	const pci_topology_view_t *view,
	const pci_function_fact_t *target,
	const pci_function_fact_t *bridge);
