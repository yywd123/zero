#pragma once

#include <kernel/device_graph_pci.h>
/* 完整定义版（`<drv/pci.h>`），不是`<arch/x86_64/drv/pci.h>`的前置声明版：
 * 本头只被需要读PCI字段的模块内TU包含，它们要`pci->location`/`sizeof(pci_function_fact_t)`。
 * 公共头`device_graph_pci.h`保持只暴露前置声明。 */
#include <drv/pci.h>
/* `pci_function_fact_validate`声明在`kernel/firmware/fact.h`。这是既有布局
 * （PCI事实的校验函数住在firmware侧），不是本次解耦引入的依赖；其归属本身值得单独处理。 */
#include <kernel/firmware/fact.h>

/* PCI facet的模块私有契约。
 *
 * facet的kind由拥有它的adapter定义；core只比较kind与size，不解释bytes。
 * 本头引入PCI类型，因此`core.c`不得包含它 —— 那会让core重新在编译期看见provider类型，
 * 而core与provider的编译期解耦正是facet存在的理由。 */

#define DEVICE_GRAPH_FACET_KIND_PCI 1U

/* 构造PCI facet，供`device_graph_add_entity`（core的通用登记入口）消费。 */
device_graph_facet_t device_graph_pci_make_facet(
		const pci_function_fact_t *pci);
const pci_function_fact_t *device_graph_pci_facet(
		const device_graph_entity_t *entity);
