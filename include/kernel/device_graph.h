#pragma once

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
 * 也只有它校验后解释。这里的不透明是语义不透明（core 不解释），不是访问保护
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

/* 只含core拥有的字段。provider特有视图由各自adapter的头提供
 * （PCI见`device_graph_pci.h`的`device_graph_pci_projection_t`）。 */
typedef struct device_graph_projection {
	uint64_t entity_id;
	uint64_t incarnation;
	uint64_t generation;
	device_graph_entity_state_t state;
	bool has_firmware;
} device_graph_projection_t;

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
/* 通用登记入口：core只接收entity身份、incarnation和一个已构造好的facet，
 * 不检查facet的kind含义（只要求kind/size非零且在容量内）。provider特有的校验归各adapter。 */
int device_graph_add_entity(device_graph_t *graph, uint64_t entity_id,
		uint64_t incarnation, const device_graph_facet_t *facet,
		device_graph_entity_t **out);
int device_graph_project_entity(const device_graph_t *graph, size_t index,
		device_graph_projection_t *projection);
int device_graph_project_entity_by_id(const device_graph_t *graph,
		uint64_t entity_id, device_graph_projection_t *projection);

/* 图存储由 core 独占读写：provider 侧一律经这些入口，不再直接摸数组。
 * 这条边界让"谁改了图"可审计，也让 core 能在入口上集中做不变量校验 ——
 * 之前 provider 直接写 `graph->relations[...]`，core 无从检查。 */
size_t device_graph_entity_count(const device_graph_t *graph);
const device_graph_entity_t *device_graph_entity_at(const device_graph_t *graph,
		size_t index);
device_graph_entity_t *device_graph_entity_at_mut(device_graph_t *graph,
		size_t index);

size_t device_graph_relation_count(const device_graph_t *graph);
const device_graph_relation_t *device_graph_relation_at(const device_graph_t *graph,
		size_t index);
/* 登记一条 relation。重复边（同 source/target/type）返回 -EEXIST，
 * 容量耗尽返回 -EOVERFLOW，两端实体不存在返回 -ENODEV。 */
int device_graph_add_relation(device_graph_t *graph, uint64_t source_entity,
		uint64_t target_entity, device_graph_relation_type_t type,
		device_graph_relation_t **out);

/* firmware 挂接事实由 core 校验后写入 entity；provider 只提供待挂接的 attachment。 */
int device_graph_set_firmware_attachment(device_graph_entity_t *entity,
		const firmware_attachment_t *attachment);

int device_graph_validate(const device_graph_t *graph);
