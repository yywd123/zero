#pragma once

#include <kernel/device_graph.h>

/* 仅 device_graph 模块实现可见的私有声明。
 *
 * 迁移步骤 1 阶段：本头只暴露从平铺 device_graph.c 拆出来的内部查找 helper。
 * core.c 拥有实现，pci.c / firmware.c / validate.c 只消费。
 * 这些符号不属于公共 API，public 契约仍在 include/kernel/device_graph.h。 */

device_graph_entity_t *device_graph_find_entity(device_graph_t *graph,
		uint64_t entity_id);

const device_graph_entity_t *device_graph_find_entity_const(
		const device_graph_t *graph, uint64_t entity_id);

device_graph_entity_t *device_graph_find_pci_entity(device_graph_t *graph,
		const acpi_pci_fact_t *firmware);

/* facet的kind由拥有它的adapter定义；core只比较kind与size，不解释bytes。 */
#define DEVICE_GRAPH_FACET_KIND_PCI 1U

/* PCI facet存取。实现归pci.c；device_graph模块内其他TU只消费，不得自行转换bytes。 */
void device_graph_pci_set_facet(device_graph_entity_t *entity,
		const pci_function_fact_t *pci);
const pci_function_fact_t *device_graph_pci_facet(
		const device_graph_entity_t *entity);
