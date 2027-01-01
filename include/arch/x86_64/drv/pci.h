#pragma once

#include <drv/pci.h>

typedef struct pci_function_fact pci_function_fact_t;
typedef struct pci_function_identity pci_function_identity_t;
typedef struct pci_topology_resolve_step pci_topology_resolve_step_t;
typedef struct pci_topology_snapshot pci_topology_snapshot_t;

int pci_topology_snapshot_capture(pci_topology_snapshot_t *snapshot);
/* 认领期有界枚举：遍历 MCFG 声明的全部 segment/bus，供 requester 审计使用。 */
int pci_enumerate_mcfg(void);

/* 生产 VT-d deny-all 激活前的 endpoint Bus Master quiesce。 */
int pci_quiesce_endpoints_before_vtd(pci_endpoint_quiesce_receipt_t *receipt);

int pci_topology_validate(const pci_topology_snapshot_t *snapshot);

int pci_topology_resolve_identity(
	const pci_topology_snapshot_t *snapshot,
	const pci_function_identity_t *identity,
	const pci_function_fact_t **out_function);

int pci_topology_resolve_by_steps(
	const pci_topology_snapshot_t *snapshot,
	uint16_t segment, uint8_t start_bus,
	const pci_topology_resolve_step_t *steps, size_t step_count,
	bool target_is_bridge, const pci_function_fact_t **out_function);

bool pci_topology_has_sibling_function(
	const pci_topology_snapshot_t *snapshot,
	const pci_function_fact_t *target);

int pci_topology_parent_bridge(
	const pci_topology_snapshot_t *snapshot,
	const pci_function_fact_t *target,
	const pci_function_fact_t **out_parent_bridge);

bool pci_topology_is_descendant_of(
	const pci_topology_snapshot_t *snapshot,
	const pci_function_fact_t *target,
	const pci_function_fact_t *bridge);
