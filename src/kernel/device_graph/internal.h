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
