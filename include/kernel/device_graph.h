#pragma once

#include <kernel/firmware/relation.h>
#include <arch/x86_64/drv/pci.h>

#define DEVICE_GRAPH_MAX_ENTITIES 256U
#define DEVICE_GRAPH_MAX_RELATIONS 512U

/* provider-private facet的字节容量上限。拥有facet的adapter用static_assert约束其具体类型不超过该值，
 * 于是上限是编译期可见的，而不是运行期溢出。 */
#define DEVICE_GRAPH_FACET_MAX 64U

typedef enum device_graph_entity_state {
	DEVICE_GRAPH_ENTITY_LIVE = 0,
	DEVICE_GRAPH_ENTITY_STALE,
} device_graph_entity_state_t;

typedef struct firmware_attachment {
	uint32_t provider_id;
	uint64_t provider_generation;
	uint64_t provider_key;
} firmware_attachment_t;

/* provider-private数据块。core只搬运与清零，不解释bytes的内容：kind与size由定义该kind的adapter写入，
 * 也只有它校验后解释。这里的不透明是**语义不透明**（core不解释），不是**访问保护**
 * （facet就在结构体里，任何持有entity指针的代码都可读）。不得据此宣称provider数据受保护。 */
typedef struct device_graph_facet {
	uint16_t kind;
	uint16_t size;
	uint8_t bytes[DEVICE_GRAPH_FACET_MAX];
} device_graph_facet_t;

typedef struct device_graph_entity {
	uint64_t entity_id;
	uint64_t incarnation;
	uint64_t generation;
	device_graph_entity_state_t state;
	device_graph_facet_t facet;
	bool has_firmware;
	firmware_attachment_t firmware;
} device_graph_entity_t;

typedef struct device_graph_projection {
	uint64_t entity_id;
	uint64_t incarnation;
	uint64_t generation;
	device_graph_entity_state_t state;
	bool has_firmware;
} device_graph_projection_t;

/* provider特有视图。core的device_graph_projection_t不含这些字段，因为它们属于PCI facet，
 * 只能由拥有该facet的adapter解释。 */
typedef struct device_graph_pci_projection {
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
} device_graph_pci_projection_t;

typedef enum device_graph_relation_type {
	DEVICE_GRAPH_REL_BUS_PARENT = 0,
	DEVICE_GRAPH_REL_FIRMWARE_DESCRIBES,
} device_graph_relation_type_t;

typedef struct device_graph_relation {
	uint64_t source_entity;
	uint64_t target_entity;
	device_graph_relation_type_t type;
	uint64_t generation;
} device_graph_relation_t;

typedef struct device_graph {
	device_graph_entity_t entities[DEVICE_GRAPH_MAX_ENTITIES];
	device_graph_relation_t relations[DEVICE_GRAPH_MAX_RELATIONS];
	size_t entity_count;
	size_t relation_count;
	uint64_t generation;
} device_graph_t;

void device_graph_init(device_graph_t *graph, uint64_t generation);
int device_graph_advance_generation(device_graph_t *graph, uint64_t generation);
uint64_t device_graph_pci_entity_id(const pci_function_fact_t *pci);
int device_graph_add_pci(device_graph_t *graph,
	const pci_function_fact_t *pci, device_graph_entity_t **out);
int device_graph_pci_project(const device_graph_t *graph, size_t index,
		device_graph_pci_projection_t *projection);
int device_graph_attach_firmware(device_graph_t *graph,
	uint64_t entity_id, const firmware_pci_relation_t *relation);
int device_graph_attach_acpi_fact(device_graph_t *graph,
	const acpi_pci_fact_t *firmware);
int device_graph_reconcile_pci(device_graph_t *graph,
		const pci_topology_snapshot_t *snapshot);
int device_graph_project_entity(const device_graph_t *graph, size_t index,
		device_graph_projection_t *projection);
int device_graph_project_entity_by_id(const device_graph_t *graph,
		uint64_t entity_id, device_graph_projection_t *projection);
int device_graph_validate(const device_graph_t *graph);
