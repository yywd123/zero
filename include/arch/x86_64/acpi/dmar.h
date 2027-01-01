#pragma once

#include <drv/pci.h>

#define DMAR_MAX_ENTRIES 64U
#define DMAR_MAX_DRHDS 16U
#define DMAR_MAX_RMRRS 16U
#define DMAR_MAX_SCOPES 32U
#define DMAR_MAX_SCOPE_STEPS PCI_TOPOLOGY_MAX_RESOLVE_STEPS

#define DMAR_SCOPE_PCI_ENDPOINT 1U
#define DMAR_SCOPE_PCI_BRIDGE 2U
#define DMAR_SCOPE_IOAPIC 3U
#define DMAR_SCOPE_MSI_HPET 4U

typedef struct dmar_scope {
	uint8_t type;
	uint8_t enumeration_id;
	uint8_t start_bus;
	uint8_t step_count;
	pci_topology_resolve_step_t steps[DMAR_MAX_SCOPE_STEPS];
} dmar_scope_t;

typedef struct dmar_drhd {
	uint16_t segment;
	uint64_t register_base;
	bool include_all;
	uint8_t scope_count;
	dmar_scope_t scopes[DMAR_MAX_SCOPES];
} dmar_drhd_t;

typedef struct dmar_rmrr {
	uint16_t segment;
	uint64_t base;
	uint64_t limit;
	uint8_t scope_count;
	dmar_scope_t scopes[DMAR_MAX_SCOPES];
} dmar_rmrr_t;

typedef struct dmar_topology {
	uint64_t proof_generation;
	uint8_t host_address_width;
	uint8_t flags;
	uint8_t drhd_count;
	uint8_t rmrr_count;
	uint8_t entry_count;
	bool proof_supported;
	dmar_drhd_t drhds[DMAR_MAX_DRHDS];
	dmar_rmrr_t rmrrs[DMAR_MAX_RMRRS];
} dmar_topology_t;

typedef struct dmar_requester_proof {
	uint64_t dmar_generation;
	pci_function_identity_t function;
	uint64_t drhd_register_base;
	uint16_t requester_id;
	bool explicit_scope;
	bool direct_root_endpoint;
} dmar_requester_proof_t;

typedef struct dmar_drhd_capability {
	uint16_t segment;
	uint64_t register_base;
	uint32_t version;
	uint64_t capability;
	uint64_t extended_capability;
	uint32_t global_status;
} dmar_drhd_capability_t;

typedef struct dmar_capability_snapshot {
	uint64_t topology_generation;
	uint8_t drhd_count;
	dmar_drhd_capability_t drhds[DMAR_MAX_DRHDS];
} dmar_capability_snapshot_t;

typedef int (*dmar_register_read_t)(void *context, uint64_t register_base,
	uint32_t offset, uint8_t width, uint64_t *value);
typedef int (*dmar_register_map_t)(void *context, uintptr_t physical_start,
	size_t byte_length, uintptr_t *virtual_start);

typedef struct dmar_register_window {
	uint64_t physical_start;
	uintptr_t virtual_start;
	uint32_t byte_length;
} dmar_register_window_t;

typedef struct dmar_register_windows {
	uint8_t count;
	dmar_register_window_t units[DMAR_MAX_DRHDS];
} dmar_register_windows_t;

typedef enum dmar_runtime_state {
	DMAR_RUNTIME_ABSENT = 0,
	DMAR_RUNTIME_TOPOLOGY_ONLY,
	DMAR_RUNTIME_CAPABILITY_ONLY,
	DMAR_RUNTIME_TOPOLOGY_REJECTED,
	DMAR_RUNTIME_CAPABILITY_REJECTED,
} dmar_runtime_state_t;

int dmar_parse(const void *table, size_t mapped_size,
	dmar_topology_t *topology);
int dmar_rmrr_ranges_for_requester(const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci,
		const pci_function_fact_t *target, uint64_t *bases,
		uint64_t *limits, size_t capacity, size_t *count);

int dmar_resolve_requester(const dmar_topology_t *topology,
	const pci_topology_snapshot_t *pci, const pci_function_fact_t *target,
	dmar_requester_proof_t *proof);
/* boot display RMRR preserve 专用：跳过 RMRR 拒绝，只解析 unit/requester 归属。 */
int dmar_resolve_boot_rmrr_requester(const dmar_topology_t *topology,
		const pci_topology_snapshot_t *pci, const pci_function_fact_t *target,
		dmar_requester_proof_t *proof);

int dmar_discover_capabilities(const dmar_topology_t *topology,
	dmar_register_read_t read_register, void *context,
	dmar_capability_snapshot_t *snapshot);
int dmar_map_register_windows(const dmar_topology_t *topology,
	const uint32_t *byte_lengths, dmar_register_map_t map_register,
	void *context, dmar_register_windows_t *windows);
int dmar_read_register_windows(void *context, uint64_t register_base,
	uint32_t offset, uint8_t width, uint64_t *value);

void dmar_runtime_capture(void);
/* 建立能力快照与 activation plan；不消费 PCI 拓扑（requester 审计在认领时）。 */
void dmar_runtime_prepare(void);
dmar_runtime_state_t dmar_runtime_state(void);
const dmar_topology_t *dmar_runtime_topology(void);
const dmar_capability_snapshot_t *dmar_runtime_capabilities(void);
const dmar_register_windows_t *dmar_runtime_register_windows(void);
