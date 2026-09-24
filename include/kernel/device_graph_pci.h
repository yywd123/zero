#pragma once

#include <kernel/device_graph.h>
#include <arch/x86_64/drv/pci.h>

/* PCI特有的图入口与视图。core（device_graph.h）不认识这里任何类型。
 *
 * 这些声明在迁移步骤2从device_graph.h迁出，使core头不再传递依赖PCI驱动头。
 * 步骤3会把add_pci进一步收窄为通用的add_entity，届时本头只保留facet解释与PCI视图。 */

typedef struct device_graph_pci_projection {
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
} device_graph_pci_projection_t;

uint64_t device_graph_pci_entity_id(const pci_function_fact_t *pci);
int device_graph_add_pci(device_graph_t *graph,
	const pci_function_fact_t *pci, device_graph_entity_t **out);
int device_graph_pci_project(const device_graph_t *graph, size_t index,
		device_graph_pci_projection_t *projection);
int device_graph_reconcile_pci(device_graph_t *graph,
		const pci_topology_snapshot_t *snapshot);
