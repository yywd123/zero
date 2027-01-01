#pragma once

#include <acpi/dmar.h>

#define VTD_MAX_REGISTER_BYTES UINT32_C(0x10000)
#define VTD_CONTEXT_TABLE_COUNT 256U
#define VTD_BLOCKED_TABLE_PAGES (1U + VTD_CONTEXT_TABLE_COUNT + 1U)
#define VTD_FAULT_LOG_CAPACITY 64U
#define VTD_FAULT_DRAIN_MAX_SCANS 4U
#define VTD_FAULT_DRAIN_MAX_RECORDS 64U
#define VTD_LEGACY_FAULT_RECORD_VALID BIT(63)
#define VTD_FAULT_STATUS_PFO BIT(0)
#define VTD_FAULT_STATUS_PPF BIT(1)
#define VTD_FAULT_STATUS_FRI_SHIFT 8U
#define VTD_FAULT_STATUS_FRI_MASK UINT32_C(0xff00)
#define VTD_FAULT_STATUS_SUPPORTED_MASK \
	(VTD_FAULT_STATUS_PFO | VTD_FAULT_STATUS_PPF | VTD_FAULT_STATUS_FRI_MASK)
#define VTD_FAULT_EVENT_CONTROL_OFFSET 0x38U
#define VTD_FAULT_EVENT_DATA_OFFSET 0x3cU
#define VTD_FAULT_EVENT_ADDRESS_OFFSET 0x40U
#define VTD_FAULT_EVENT_UPPER_ADDRESS_OFFSET 0x44U
#define VTD_FAULT_EVENT_MASKED BIT(31)
#define VTD_FAULT_EVENT_PENDING BIT(24)
#define VTD_GLOBAL_STATUS_TRANSLATION_ENABLED BIT(31)
#define VTD_GLOBAL_STATUS_QUEUED_INVALIDATION_ENABLED BIT(26)
#define VTD_GLOBAL_STATUS_INTERRUPT_REMAP_ENABLED BIT(25)
#define VTD_CONTEXT_COMMAND_INVALIDATION_BUSY BIT(63)
#define VTD_IOTLB_INVALIDATION_BUSY BIT(63)
#define VTD_REGISTER_GLOBAL_STATUS_OFFSET 0x1cU
#define VTD_REGISTER_GLOBAL_COMMAND_OFFSET 0x18U
#define VTD_REGISTER_ROOT_TABLE_ADDRESS_OFFSET 0x20U
#define VTD_REGISTER_CONTEXT_COMMAND_OFFSET 0x28U
#define VTD_REGISTER_FAULT_STATUS_OFFSET 0x34U

typedef struct vtd_unit_profile {
	uint16_t segment;
	uint64_t register_base;
	uint8_t version_major;
	uint8_t version_minor;
	uint8_t selected_agaw_bits;
	uint8_t second_level_levels;
	uint8_t context_aw;
	uint8_t physical_address_width_bits;
	uint32_t domain_count;
	uint16_t blocked_domain_id;
	bool coherent;
	bool table_writeback_required;
	bool caching_mode;
	bool write_buffer_flush_required;
	bool queued_invalidation_supported;
	bool page_selective_invalidation_supported;
	uint32_t iotlb_register_offset;
	uint32_t fault_record_offset;
	uint16_t fault_record_count;
	uint32_t required_register_bytes;
} vtd_unit_profile_t;

typedef struct vtd_requester_plan {
	pci_function_identity_t function;
	uint16_t requester_id;
	uint8_t unit_index;
	bool explicit_scope;
} vtd_requester_plan_t;

typedef struct vtd_unit_table_plan {
	uint16_t blocked_domain_id;
	uint8_t selected_agaw_bits;
	uint8_t second_level_levels;
	uint16_t root_page_count;
	uint16_t context_page_count;
	uint16_t blocked_second_level_page_count;
	bool cover_all_requester_ids;
	bool require_dma32_table_pages;
} vtd_unit_table_plan_t;

typedef struct vtd_activation_plan {
	uint64_t topology_generation;
	uint64_t pci_generation;
	uint8_t unit_count;
	uint16_t requester_count;
	bool legacy_mode;
	bool all_units_translation_disabled;
	bool all_requesters_uniquely_owned;
	bool rmrr_absent;
	bool fault_handling_required;
	bool invalidation_required;
	bool requester_audit_deferred;
	vtd_unit_profile_t units[DMAR_MAX_DRHDS];
	vtd_unit_table_plan_t tables[DMAR_MAX_DRHDS];
	vtd_requester_plan_t requesters[PCI_TOPOLOGY_MAX_FUNCTIONS];
} vtd_activation_plan_t;

typedef int (*vtd_table_page_allocate_t)(void *private,
	uintptr_t *out_physical, void **out_virtual);
typedef void (*vtd_table_page_free_t)(void *private,
	uintptr_t physical, void *virtual_address);

typedef struct vtd_table_page_allocator {
	vtd_table_page_allocate_t allocate;
	vtd_table_page_free_t free;
	void *private;
} vtd_table_page_allocator_t;

/* Kernel table-page allocator: exact DMA32 pages with direct-map aliases. */
vtd_table_page_allocator_t vtd_table_page_allocator(void);

typedef struct vtd_table_storage {
	uint8_t unit_count;
	uint16_t allocated_page_count[DMAR_MAX_DRHDS];
	uint16_t page_count[DMAR_MAX_DRHDS];
	uintptr_t physical[DMAR_MAX_DRHDS][VTD_BLOCKED_TABLE_PAGES];
	void *virtual_address[DMAR_MAX_DRHDS][VTD_BLOCKED_TABLE_PAGES];
} vtd_table_storage_t;

typedef int (*vtd_table_writeback_t)(void *private,
	const void *virtual_address, size_t size);

typedef struct vtd_table_publisher {
	vtd_table_writeback_t writeback;
	void *private;
} vtd_table_publisher_t;

typedef struct vtd_table_publication {
	uint8_t unit_count;
	bool unit_published[DMAR_MAX_DRHDS];
} vtd_table_publication_t;

typedef struct vtd_activation_backend {
	int (*fault_ready)(void *private, size_t unit);
	int (*install_root)(void *private, size_t unit, uintptr_t root_physical);
	int (*flush_write_buffer)(void *private, size_t unit);
	int (*invalidate_context)(void *private, size_t unit);
	int (*invalidate_iotlb)(void *private, size_t unit);
	int (*requesters_ready)(void *private);
	int (*enable_translation)(void *private, size_t unit);
	int (*translation_enabled)(void *private, size_t unit, bool *enabled);
	void *private;
} vtd_activation_backend_t;

typedef struct vtd_activation_receipt {
	uint64_t topology_generation;
	uint8_t unit_count;
	int first_error;
	uint64_t fault_epoch[DMAR_MAX_DRHDS];
	uint32_t fault_unmask_attempted_mask;
	uint32_t fault_ready_mask;
	uint32_t root_committed_mask;
	uint32_t root_installed_mask;
	uint32_t write_buffer_flushed_mask;
	uint32_t context_invalidated_mask;
	uint32_t iotlb_invalidated_mask;
	uint32_t translation_command_mask;
	uint32_t translation_enabled_mask;
	uint32_t final_translation_enabled_mask;
	bool quarantine_required;
} vtd_activation_receipt_t;

typedef enum vtd_runtime_state {
	VTD_RUNTIME_UNAVAILABLE,
	VTD_RUNTIME_PLAN_READY,
	VTD_RUNTIME_PREPARING,
	VTD_RUNTIME_FAULT_COMMITTED,
	VTD_RUNTIME_ROOT_COMMITTED,
	VTD_RUNTIME_ACTIVE,
	VTD_RUNTIME_FAILED_PRE_ROOT,
	VTD_RUNTIME_FATAL_STOP,
} vtd_runtime_state_t;

typedef struct vtd_activation_authority {
	volatile uint32_t state;
	volatile uint32_t fatal_claim;
	volatile uint32_t receipt_writer;
	volatile uint64_t receipt_sequence;
	vtd_activation_receipt_t receipt;
} vtd_activation_authority_t;

typedef struct vtd_fault_record {
	uint64_t sequence;
	uint64_t epoch;
	uint64_t topology_generation;
	uint64_t timestamp_ns;
	uint64_t register_base;
	uint64_t raw_low;
	uint64_t raw_high;
	uint16_t segment;
	uint8_t unit;
	uint32_t fault_status;
} vtd_fault_record_t;

typedef struct vtd_fault_decoded {
	bool present;
	bool is_write;
	bool pasid_valid;
	uint8_t reason;
	uint16_t requester_id;
	uint16_t pasid;
	uintptr_t fault_information;
} vtd_fault_decoded_t;

typedef struct vtd_fault_log {
	uint64_t next_sequence;
	uint64_t current_epoch;
	size_t count;
	bool overflowed;
	uint32_t hardware_overflow_count;
	uint32_t last_overflow_fault_status;
	uint64_t last_overflow_timestamp_ns;
	uint8_t last_overflow_unit;
	vtd_fault_record_t records[VTD_FAULT_LOG_CAPACITY];
} vtd_fault_log_t;

typedef struct vtd_fault_drain_backend {
	int (*read_status)(void *private, size_t unit, uint32_t *status);
	int (*read_record)(void *private, size_t unit, size_t record,
		bool *present, uint64_t *raw_low, uint64_t *raw_high);
	int (*ack_record)(void *private, size_t unit, size_t record,
		uint64_t raw_low, uint64_t raw_high);
	int (*clear_overflow)(void *private, size_t unit);
	void *private;
} vtd_fault_drain_backend_t;

typedef struct vtd_fault_drain_receipt {
	uint16_t scans;
	uint16_t inspected;
	uint16_t persisted;
	uint16_t acknowledged;
	bool overflow_observed;
	bool fail_stop_required;
} vtd_fault_drain_receipt_t;

typedef struct vtd_register_io {
	int (*read64)(void *private, size_t unit, uint32_t offset,
		uint64_t *value);
	int (*write64)(void *private, size_t unit, uint32_t offset,
		uint64_t value);
	void *private;
} vtd_register_io_t;

typedef struct vtd_register32_io {
	int (*read32)(void *private, size_t unit, uint32_t offset,
		uint32_t *value);
	int (*write32)(void *private, size_t unit, uint32_t offset,
		uint32_t value);
	void *private;
} vtd_register32_io_t;

typedef struct vtd_register_window_io {
	const vtd_activation_plan_t *plan;
	const dmar_register_windows_t *windows;
} vtd_register_window_io_t;

typedef struct vtd_pci_command_reader {
	int (*read)(void *private, uint16_t segment, uint8_t bus, uint8_t device,
		uint8_t function, uint16_t *command);
	void *private;
} vtd_pci_command_reader_t;

typedef struct vtd_preflight_receipt {
	uint16_t requester_count;
	uint32_t requester_checked_mask[PCI_TOPOLOGY_MAX_FUNCTIONS / 32 + 1];
	uint32_t unit_checked_mask;
	bool all_requesters_bus_master_disabled;
	uint16_t active_requester_count;
	bool all_requesters_readable;
	bool all_register_engines_idle;
} vtd_preflight_receipt_t;

typedef struct vtd_fault_msi {
	uint32_t address;
	uint32_t upper_address;
	uint32_t data;
} vtd_fault_msi_t;

typedef struct vtd_fault_readiness_backend {
	int (*mask)(void *private, size_t unit);
	int (*allocate_vector)(void *private, size_t unit, uint8_t *vector);
	int (*register_handler)(void *private, size_t unit, uint8_t vector);
	int (*program_msi)(void *private, size_t unit, uint8_t vector);
	int (*initial_drain)(void *private, size_t unit);
	int (*unmask)(void *private, size_t unit);
	int (*wait_quiet)(void *private, size_t unit, uint8_t vector);
	int (*read_epoch)(void *private, size_t unit, uint64_t *epoch);
	int (*post_drain)(void *private, size_t unit);
	int (*unregister_handler)(void *private, size_t unit, uint8_t vector);
	int (*cancel_vector)(void *private, size_t unit, uint8_t vector);
	int (*retire_vector)(void *private, size_t unit, uint8_t vector);
	void *private;
} vtd_fault_readiness_backend_t;

typedef struct vtd_fault_readiness_receipt {
	uint8_t unit_count;
	uint32_t masked_mask;
	uint32_t vector_allocated_mask;
	uint32_t handler_registered_mask;
	uint32_t msi_program_attempted_mask;
	uint32_t msi_programmed_mask;
	uint32_t msi_remasked_mask;
	uint32_t initial_drain_mask;
	uint32_t unmask_attempted_mask;
	uint32_t unmasked_mask;
	uint32_t quiet_mask;
	uint32_t remasked_mask;
	uint32_t post_drain_mask;
	uint32_t vector_retired_mask;
	uint64_t fault_epoch[DMAR_MAX_DRHDS];
	uint8_t vectors[DMAR_MAX_DRHDS];
	bool quarantine_required;
} vtd_fault_readiness_receipt_t;

typedef struct vtd_fault_runtime {
	const vtd_activation_plan_t *plan;
	const vtd_register32_io_t *register32_io;
	const vtd_register_io_t *register_io;
	vtd_fault_log_t log;
	uint8_t unit;
	uint64_t interrupt_count;
	bool fail_stop;
} vtd_fault_runtime_t;

#ifndef ZERO_HOST_TEST
typedef struct vtd_fault_backend_context {
	const vtd_activation_plan_t *plan;
	vtd_register_window_io_t register_context;
	vtd_register_io_t register64_io;
	vtd_register32_io_t register32_io;
	vtd_fault_runtime_t runtimes[DMAR_MAX_DRHDS];
	uint32_t destination_apic_id;
} vtd_fault_backend_context_t;

int vtd_fault_backend_init(vtd_fault_backend_context_t *context,
	const vtd_activation_plan_t *plan, const dmar_register_windows_t *windows,
	vtd_fault_readiness_backend_t *backend);
#endif

typedef enum vtd_plan_state {
	VTD_PLAN_UNAVAILABLE,
	VTD_PLAN_READY,
	VTD_PLAN_REJECTED_CACHE_MAINTENANCE,
	VTD_PLAN_REJECTED_UNSUPPORTED,
} vtd_plan_state_t;

int vtd_interpret_unit_capability(const dmar_drhd_capability_t *raw,
	uint8_t host_address_width, vtd_unit_profile_t *profile);
int vtd_register_read64(void *private, size_t unit,
	uint32_t offset, uint64_t *value);
int vtd_register_write64(void *private, size_t unit,
	uint32_t offset, uint64_t value);
int vtd_register_read32(void *private, size_t unit,
	uint32_t offset, uint32_t *value);
int vtd_register_write32(void *private, size_t unit,
	uint32_t offset, uint32_t value);
int vtd_register_windows_validate(const vtd_activation_plan_t *plan,
	const dmar_register_windows_t *windows);
int vtd_preflight_requesters(const vtd_activation_plan_t *plan,
	const vtd_pci_command_reader_t *reader, vtd_preflight_receipt_t *receipt);
int vtd_preflight_registers(const vtd_activation_plan_t *plan,
	const vtd_register32_io_t *register32_io,
	const vtd_register_io_t *register64_io, vtd_preflight_receipt_t *receipt);
#ifndef ZERO_HOST_TEST
int vtd_runtime_activate_deny_all(const vtd_activation_plan_t *plan,
	const pci_topology_snapshot_t *pci, const dmar_register_windows_t *windows);
#endif
int vtd_build_activation_plan(const dmar_topology_t *topology,
	const dmar_capability_snapshot_t *capabilities,
	const pci_topology_snapshot_t *pci, vtd_activation_plan_t *plan);
int vtd_activation_plan_validate_pci(const vtd_activation_plan_t *plan,
	const pci_topology_snapshot_t *pci);
typedef struct vtd_requester_audit {
	uint64_t topology_generation;
	pci_function_identity_t function;
	uint16_t requester_id;
	uint8_t unit_index;
	bool explicit_scope;
	bool direct_root_endpoint;
	uint8_t rmrr_count;
	struct {
		uint64_t base;
		uint64_t limit;
	} rmrrs[DMAR_MAX_RMRRS];
} vtd_requester_audit_t;

/*
 * 纯解析：只为目标 function 证明唯一 DRHD 归属，不读硬件、不改状态。
 * 认领路径用它；activation 不再调用（A2）。
 */
int vtd_requester_audit_resolve(const dmar_topology_t *topology,
	const pci_topology_snapshot_t *pci, const pci_function_fact_t *target,
	vtd_requester_audit_t *audit);
int vtd_requester_audit_resolve_with_rmrr(const dmar_topology_t *topology,
	const pci_topology_snapshot_t *pci, const pci_function_fact_t *target,
	vtd_requester_audit_t *audit);
#ifndef ZERO_HOST_TEST
/* 认领期入口：读取目标配置空间并在需要时做一次有界 MCFG 枚举。 */
int vtd_requester_audit(uint16_t segment, uint8_t bus, uint8_t device,
	uint8_t function, vtd_requester_audit_t *audit);
int vtd_requester_audit_with_rmrr(uint16_t segment, uint8_t bus,
	uint8_t device, uint8_t function, vtd_requester_audit_t *audit);
#endif

int vtd_table_storage_allocate(const vtd_activation_plan_t *plan,
	const vtd_table_page_allocator_t *allocator,
	vtd_table_storage_t *storage);
void vtd_table_storage_release(const vtd_table_page_allocator_t *allocator,
	vtd_table_storage_t *storage);
int vtd_table_image_build(const vtd_activation_plan_t *plan,
	vtd_table_storage_t *storage);
int vtd_table_image_publish(const vtd_activation_plan_t *plan,
	const vtd_table_storage_t *storage,
	const vtd_table_publisher_t *publisher,
	vtd_table_publication_t *publication);
int vtd_activate_published_tables(const vtd_activation_plan_t *plan,
	const vtd_table_storage_t *storage,
	const vtd_table_publication_t *publication,
	const vtd_activation_backend_t *backend,
	vtd_activation_authority_t *authority,
	vtd_activation_receipt_t *receipt);
void vtd_fault_log_init(vtd_fault_log_t *log);
int vtd_fault_decode(uint64_t raw_low, uint64_t raw_high,
	vtd_fault_decoded_t *decoded);
int vtd_fault_log_append(vtd_fault_log_t *log,
	const vtd_activation_plan_t *plan, size_t unit, uint64_t timestamp_ns,
	uint32_t fault_status, uint64_t raw_low, uint64_t raw_high);
const vtd_fault_record_t *vtd_fault_log_at(const vtd_fault_log_t *log,
	size_t index);
int vtd_fault_drain_unit(vtd_fault_log_t *log,
	const vtd_activation_plan_t *plan, size_t unit, uint64_t timestamp_ns,
	const vtd_fault_drain_backend_t *backend,
	vtd_fault_drain_receipt_t *receipt);
int vtd_fault_drain_legacy(vtd_fault_log_t *log,
	const vtd_activation_plan_t *plan, size_t unit, uint64_t timestamp_ns,
	const vtd_register32_io_t *register32_io,
	const vtd_register_io_t *register_io,
	vtd_fault_drain_receipt_t *receipt);
int vtd_fault_readiness_prepare(const vtd_activation_plan_t *plan,
	const vtd_fault_readiness_backend_t *backend,
	vtd_activation_authority_t *authority,
	vtd_fault_readiness_receipt_t *receipt);
int vtd_fault_msi_build(uint32_t apic_id, uint8_t vector,
	vtd_fault_msi_t *msi);
int vtd_fault_event_reset_validate(const vtd_register32_io_t *register_io,
	size_t unit);
int vtd_fault_event_program_masked(const vtd_register32_io_t *register_io,
	size_t unit, const vtd_fault_msi_t *msi);
int vtd_fault_event_unmask(const vtd_register32_io_t *register_io,
	size_t unit);
int vtd_fault_event_wait_quiet(const vtd_register32_io_t *register_io,
	size_t unit, uint64_t timeout_ns);
int vtd_fault_runtime_init(vtd_fault_runtime_t *runtime,
	const vtd_activation_plan_t *plan,
	const vtd_register32_io_t *register32_io,
	const vtd_register_io_t *register_io, size_t unit);
int vtd_fault_runtime_begin_epoch(vtd_fault_runtime_t *runtime,
	uint64_t *epoch);
int vtd_fault_runtime_handle(vtd_fault_runtime_t *runtime,
	uint64_t timestamp_ns);

void vtd_runtime_plan(const dmar_topology_t *topology,
	const dmar_capability_snapshot_t *capabilities,
	const pci_topology_snapshot_t *pci);
void vtd_runtime_plan_invalidate(void);
const vtd_activation_plan_t *vtd_runtime_activation_plan(void);
vtd_plan_state_t vtd_runtime_plan_state(void);
void vtd_activation_authority_init(vtd_activation_authority_t *authority,
	const vtd_activation_plan_t *plan);
int vtd_activation_authority_begin(vtd_activation_authority_t *authority);
vtd_runtime_state_t vtd_activation_authority_state(
	const vtd_activation_authority_t *authority);
int vtd_activation_authority_receipt_read(
	const vtd_activation_authority_t *authority,
	vtd_activation_receipt_t *receipt);
vtd_runtime_state_t vtd_runtime_state(void);
int vtd_runtime_activation_receipt_read(vtd_activation_receipt_t *receipt);
#ifndef ZERO_HOST_TEST
const vtd_fault_readiness_backend_t *vtd_runtime_fault_backend(void);
int vtd_runtime_fault_readiness_receipt_read(
	vtd_fault_readiness_receipt_t *receipt);
int vtd_runtime_fault_runtime_read(size_t unit, vtd_fault_runtime_t *runtime);
#endif
