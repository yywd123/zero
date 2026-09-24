#pragma once

#include <kernel/device_graph.h>

/* 仅 device_graph 模块实现可见的私有声明。
 *
 * core.c 拥有实现，pci.c / firmware.c / validate.c 只消费。
 * 本头**不得引入任何provider类型**：core实现只能看到它，这是core与provider解耦的编译期边界。
 * provider侧的模块私有声明见`pci_internal.h`。 */

device_graph_entity_t *device_graph_find_entity(device_graph_t *graph,
		uint64_t entity_id);

const device_graph_entity_t *device_graph_find_entity_const(
		const device_graph_t *graph, uint64_t entity_id);
