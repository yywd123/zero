#pragma once

#include <utils/list.h>

#define PCI_VENDOR_INVALID 0xffff

#define PCI_TOPOLOGY_MAX_FUNCTIONS 256U
#define PCI_TOPOLOGY_MAX_RESOLVE_STEPS 8U

#define PCI_CONFIG_VENDOR 0x00
#define PCI_CONFIG_DEVICE 0x02
#define PCI_CONFIG_COMMAND 0x04
#define PCI_CONFIG_STATUS 0x06
#define PCI_CONFIG_REVISION 0x08
#define PCI_CONFIG_PROG_IF 0x09
#define PCI_CONFIG_SUBCLASS 0x0a
#define PCI_CONFIG_CLASS 0x0b
#define PCI_CONFIG_CACHE_LN 0x0c
#define PCI_CONFIG_LATENCY 0x0d
#define PCI_CONFIG_HEADER_TYPE 0x0e
#define PCI_CONFIG_BIST 0x0f
#define PCI_CONFIG_BAR0 0x10
#define PCI_CONFIG_BAR1 0x14
#define PCI_CONFIG_BAR2 0x18
#define PCI_CONFIG_BAR3 0x1c
#define PCI_CONFIG_BAR4 0x20
#define PCI_CONFIG_BAR5 0x24
#define PCI_CONFIG_PRIMARY_BUS 0x18
#define PCI_CONFIG_SEC_BUS 0x19
#define PCI_CONFIG_SUBORDINATE_BUS 0x1a
#define PCI_CONFIG_CAP_PTR 0x34
#define PCI_CONFIG_INTR_LINE 0x3c
#define PCI_CONFIG_INTR_PIN 0x3d

#define PCI_COMMAND_IO_SPACE BIT(0)
#define PCI_COMMAND_MEMORY_SPACE BIT(1)
#define PCI_COMMAND_BUS_MASTER BIT(2)

#define PCI_HEADER_TYPE_NORMAL 0x00
#define PCI_HEADER_TYPE_BRIDGE 0x01
#define PCI_HEADER_TYPE_CARDBUS 0x02
#define PCI_HEADER_TYPE_MULTIFN BIT(7)

#define PCI_HEADER_TYPE(header_type) ((header_type) & 0x7f)
#define PCI_HEADER_TYPE_IS_MULTIFN(header_type)                                \
	(!!((header_type) & PCI_HEADER_TYPE_MULTIFN))

#define PCI_CLASS_BRIDGE_HOST 0x0600
#define PCI_CLASS_BRIDGE_PCI 0x0604

typedef struct pci_bar_info {
	uintptr_t addr;
	uintptr_t size;
	uint32_t flags;
} pci_bar_info_t;

typedef struct pci_function_location {
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
} pci_function_location_t;

typedef struct pci_function_identity {
	pci_function_location_t location;
	uint64_t generation;
	uint64_t incarnation;
} pci_function_identity_t;

typedef struct pci_function_runtime_state {
	pci_function_location_t location;
	uint64_t generation;
	uint64_t incarnation;
	uint32_t raw_bars[6];
	pci_bar_info_t cached_bar_info[6];
	uint8_t bar_probed_mask;
	uint8_t bar_valid_mask;
} pci_function_runtime_state_t;

static inline bool pci_function_location_equal(
		const pci_function_location_t *left,
		const pci_function_location_t *right) {
	return left && right
		&& left->segment == right->segment
		&& left->bus == right->bus
		&& left->device == right->device
		&& left->function == right->function;
}

static inline bool pci_function_location_same_device(
		const pci_function_location_t *left,
		const pci_function_location_t *right) {
	return left && right
		&& left->segment == right->segment
		&& left->bus == right->bus
		&& left->device == right->device;
}

static inline bool pci_function_identity_equal(
		const pci_function_identity_t *left,
		const pci_function_identity_t *right) {
	return left && right
		&& pci_function_location_equal(&left->location, &right->location)
		&& left->generation == right->generation
		&& left->incarnation == right->incarnation;
}

typedef struct pci_function_fact {
	/* Frozen PCI function observation; mutable probe state lives in runtime. */
	pci_function_location_t location;
	pci_function_location_t parent_bridge_location;
	uint64_t generation;
	uint64_t incarnation;
	uint16_t vendor_id;
	uint16_t device_id;
	uint8_t revision;
	uint8_t prog_if;
	uint8_t class_code;
	uint8_t subclass;
	uint8_t header_type;
	uint8_t irq_line;
	uint8_t irq_pin;
	uint8_t bridge_primary_bus;
	uint8_t bridge_secondary_bus;
	uint8_t bridge_subordinate_bus;
	bool bridge_bus_valid;
	bool has_parent_bridge;
} pci_function_fact_t;

typedef struct pci_topology_resolve_step {
	uint8_t device;
	uint8_t function;
} pci_topology_resolve_step_t;

typedef struct pci_topology_snapshot {
	pci_function_fact_t functions[PCI_TOPOLOGY_MAX_FUNCTIONS];
	size_t count;
	uint64_t generation;
} pci_topology_snapshot_t;

static inline pci_function_identity_t pci_function_identity_from_fact(
		const pci_function_fact_t *fact) {
	return fact ? (pci_function_identity_t) {
		.location = fact->location,
		.generation = fact->generation,
		.incarnation = fact->incarnation,
	} : (pci_function_identity_t){0};
}

static inline bool pci_function_bridge_routing_valid(
		const pci_function_fact_t *fact) {
	if(!fact)
		return false;
	if(PCI_HEADER_TYPE(fact->header_type) != PCI_HEADER_TYPE_BRIDGE)
		return !fact->bridge_bus_valid
			&& fact->bridge_primary_bus == 0
			&& fact->bridge_secondary_bus == 0
			&& fact->bridge_subordinate_bus == 0;
	return fact->bridge_bus_valid
		&& fact->bridge_primary_bus == fact->location.bus
		&& fact->bridge_secondary_bus > fact->bridge_primary_bus
		&& fact->bridge_secondary_bus <= fact->bridge_subordinate_bus;
}

/* PCI事实的形状校验：只检查字段是否自洽，不判断设备是否存在、是否已授权。
 * 与`pci_function_bridge_routing_valid`同族，因此与它同住PCI侧：
 * firmware只*消费*PCI fact，不定义它的校验（此前它住在`kernel/firmware/fact.h`，
 * 导致device_graph的私有头必须include firmware头才能校验PCI facet）。 */
static inline int pci_function_fact_validate(const pci_function_fact_t *fact) {
	if(!fact || fact->location.device > 31 || fact->location.function > 7
			|| fact->generation == 0 || fact->incarnation == 0
			|| fact->vendor_id == PCI_VENDOR_INVALID
			|| !pci_function_bridge_routing_valid(fact)
			|| (fact->has_parent_bridge
				&& (fact->parent_bridge_location.device > 31
					|| fact->parent_bridge_location.function > 7)))
		return -EINVAL;
	return 0;
}

typedef struct pci_config_access_ops {
	uint32_t (*read)(void *context, const pci_function_location_t *location,
			uint16_t offset, int width);
	void (*write)(void *context, const pci_function_location_t *location,
			uint16_t offset, uint32_t value, int width);
	void *context;
} pci_config_access_ops_t;

typedef struct pci_endpoint_quiesce_receipt {
	uint32_t functions_checked;
	uint32_t endpoints_checked;
	uint32_t non_endpoints_skipped;
	uint32_t bus_master_cleared;
	int32_t first_error;
} pci_endpoint_quiesce_receipt_t;

/*
 * 清除快照中每个 endpoint function 的 PCI_COMMAND.BUS_MASTER，写后 readback。
 * bridge/class 0x06 function 不在此切片处理范围内，保留其 command。
 * 读/写/readback 失败返回 -EIO 并记录 first_error。
 */
int pci_endpoint_quiesce(const pci_topology_snapshot_t *snapshot,
		const pci_config_access_ops_t *ops,
		pci_endpoint_quiesce_receipt_t *receipt);

bool pci_requester_id_checked(uint8_t bus, uint8_t dev, uint8_t func,
	uint16_t *out_requester_id);

#define PCI_BAR_IS_IO(bar_lo) ((bar_lo) & BIT(0))
#define PCI_BAR_IO_ATTR_MASK (BIT(1) | BIT(0))

#define PCI_BAR_MMIO_TYPE_32BIT (0)
#define PCI_BAR_MMIO_TYPE_64BIT (BIT(2))
#define PCI_BAR_MMIO_TYPE_RESERVED (BIT(2) | BIT(1))
#define PCI_BAR_MMIO_TYPE_MASK (BIT(2) | BIT(1))
#define PCI_BAR_MMIO_PREFETCHABLE (BIT(3))
#define PCI_BAR_MMIO_IS_PREFETCHABLE(bar_lo) ((bar_lo) & PCI_BAR_MMIO_PREFETCHABLE)
#define PCI_BAR_MMIO_ATTR_MASK (BIT(3) | BIT(2) | BIT(1) | BIT(0))

#define PCI_BAR_MMIO_IS_64BIT(bar) \
	(((bar) & PCI_BAR_MMIO_TYPE_MASK) == PCI_BAR_MMIO_TYPE_64BIT)
#define PCI_BAR_MMIO_TYPE_VALID(bar) \
	(((bar) & PCI_BAR_MMIO_TYPE_MASK) != PCI_BAR_MMIO_TYPE_RESERVED)

#define PCI_BAR_IO_ADDRESS(bar) ((uint32_t)(bar) & ~PCI_BAR_IO_ATTR_MASK)
#define PCI_BAR_MMIO_ADDRESS(bar_hi, bar_lo) (((uintptr_t)(bar_hi) << 32) | ((uint32_t)(bar_lo) & ~PCI_BAR_MMIO_ATTR_MASK))

static inline uintptr_t pci_bar_size32(uint32_t size_raw, bool is_io) {
	//	这个一定是u32 如果u64 高32位被翻转后会全1
	uint32_t size_mask = is_io ? PCI_BAR_IO_ADDRESS(size_raw) : PCI_BAR_MMIO_ADDRESS(0, size_raw);
	return size_mask ? ~size_mask + 1 : 0;
}

static inline uintptr_t pci_bar_size64(uint32_t size_raw_hi, uint32_t size_raw_lo) {
 uintptr_t size_mask = PCI_BAR_MMIO_ADDRESS(size_raw_hi, size_raw_lo);
 return size_mask ? ~size_mask + 1 : 0;
}

#define PCI_BAR_INFO_IO BIT(0)
#define PCI_BAR_INFO_MMIO_64BITS BIT(1)
#define PCI_BAR_INFO_MMIO_PREFETCHABLE BIT(2)

bool pci_function_bar_is_high_half(const pci_function_fact_t *fact,
	const pci_function_runtime_state_t *runtime, uint8_t bar_index);

//	该函数会缓存以往结果
int pci_function_runtime_state_init(pci_function_runtime_state_t *runtime,
	const pci_function_fact_t *fact);
bool pci_function_query_bar_info(const pci_function_identity_t *identity,
	uint8_t bar_index, pci_bar_info_t *out);

#ifdef ZERO_HOST_TEST
typedef struct pci_probe_test_backend {
	uint32_t (*read)(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func, uint16_t offset, int width);
	void (*write)(uint16_t segment, uint8_t bus, uint8_t dev,
		uint8_t func, uint16_t offset, uint32_t value, int width);
	const pci_function_fact_t *fact;
	pci_function_runtime_state_t *runtime;
} pci_probe_test_backend_t;
void pci_probe_set_test_backend(const pci_probe_test_backend_t *backend);
#endif

uint32_t pci_read_config_segment(uint16_t segment, uint8_t bus, uint8_t dev,
	uint8_t func, uint16_t offset, int width);
void pci_write_config_segment(uint16_t segment, uint8_t bus, uint8_t dev,
	uint8_t func, uint16_t offset, uint32_t val, int width);
bool pci_config_available(uint16_t segment, uint8_t bus);
size_t pci_config_space_size(uint16_t segment, uint8_t bus);

void pci_topology_init(void);

int pci_enumerate_segment(
	const pci_function_location_t *parent_bridge_location,
	uint16_t segment,
	uint8_t bus);
int pci_function_current_fact(const pci_function_location_t *location,
	pci_function_fact_t *out);

/* Initialize architecture PCI config-space access before enumeration. */
void pci_config_access_init_arch(void);

#include_next <drv/pci.h>
