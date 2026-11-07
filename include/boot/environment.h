#pragma once

#define BOOT_ENV_PROVIDER_PRIVATE_CAPACITY 128

typedef struct boot_query_scope boot_query_scope_t;

#define BOOT_ENV_MILESTONE_PROVIDER_READY BIT(0)
#define BOOT_ENV_MILESTONE_ALLOCATION_SEALED BIT(1)
#define BOOT_ENV_MILESTONE_PROVIDER_PRIVATE0 BIT(2)
#define BOOT_ENV_MILESTONE_PROVIDER_PRIVATE1 BIT(3)
#define BOOT_ENV_MILESTONE_PROVIDER_PRIVATE2 BIT(4)
#define BOOT_ENV_PROVIDER_MILESTONE_MASK (BIT(5) - 1)

#define BOOT_ENV_HANDOFF_BOOTSTRAP_ADDRESS_SPACE BIT(0)
#define BOOT_ENV_HANDOFF_MEMORY_BOOTSTRAP_READY BIT(1)
#define BOOT_ENV_HANDOFF_FINAL_DIRECT_MAP_READY BIT(2)
#define BOOT_ENV_HANDOFF_MEMORY_FULLY_PUBLISHED BIT(3)
#define BOOT_ENV_HANDOFF_FIRMWARE_TABLES_CONSUMED BIT(4)
#define BOOT_ENV_HANDOFF_DEFERRED_RECLAIM_COMPLETE BIT(5)
#define BOOT_ENV_HANDOFF_MASK (BIT(6) - 1)

typedef struct boot_env_requirements {
	uint64_t required_provider_milestones;
	uint64_t required_architecture_prerequisites;
	uint64_t hard_required_handoffs;
	uint64_t optional_handoffs;
	uint64_t optional_absent_allowed;
	uint64_t policy_skipped_handoffs;
} boot_env_requirements_t;

typedef enum boot_view_lifetime {
	BOOT_VIEW_CALLBACK,
	BOOT_VIEW_PERSISTENT,
} boot_view_lifetime_t;

typedef enum boot_firmware_table_kind {
	BOOT_FIRMWARE_TABLE_ACPI_RSDP,
} boot_firmware_table_kind_t;

typedef struct boot_firmware_table_view {
	const void *bytes;
	uintptr_t physical_start;
	size_t byte_length;
	boot_view_lifetime_t lifetime;
} boot_firmware_table_view_t;

typedef enum boot_memory_kind {
	BOOT_MEMORY_RAM,
	BOOT_MEMORY_MMIO,
	BOOT_MEMORY_IO_PORT,
	BOOT_MEMORY_PERSISTENT,
	BOOT_MEMORY_UNKNOWN,
} boot_memory_kind_t;

typedef enum boot_memory_owner {
	BOOT_MEMORY_OWNER_NONE,
	BOOT_MEMORY_OWNER_KERNEL,
	BOOT_MEMORY_OWNER_FIRMWARE,
	BOOT_MEMORY_OWNER_PLATFORM,
} boot_memory_owner_t;

/* firmware 内存的启动期分类；不是 device/authority 分类。 */
typedef enum boot_memory_firmware_class {
	BOOT_MEMORY_FIRMWARE_NONE = 0,
	BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM,
	BOOT_MEMORY_FIRMWARE_ACPI_NVS,
	BOOT_MEMORY_FIRMWARE_RUNTIME_SERVICES,
	BOOT_MEMORY_FIRMWARE_RESERVED,
} boot_memory_firmware_class_t;

#define BOOT_MEMORY_MANAGEABLE BIT(0)
#define BOOT_MEMORY_RUNTIME BIT(1)
#define BOOT_MEMORY_BOOTSTRAP_MAPPED BIT(2)

typedef struct boot_memory_entry {
	uintptr_t physical_start;
	uint64_t page_count;
	boot_memory_kind_t kind;
	boot_memory_owner_t owner;
	boot_memory_firmware_class_t firmware_class;
	uint32_t attributes;
} boot_memory_entry_t;

typedef struct boot_mapping_range {
	uintptr_t physical_start;
	uint64_t page_count;
} boot_mapping_range_t;

typedef struct boot_payload_view {
	uintptr_t physical_start;
	size_t byte_length;
	uint64_t page_count;
} boot_payload_view_t;

typedef enum boot_resource_kind {
	BOOT_RESOURCE_KERNEL_IMAGE,
	BOOT_RESOURCE_COMMAND_LINE,
	BOOT_RESOURCE_FIRMWARE_TABLE,
	BOOT_RESOURCE_FINAL_MEMORY_MAP,
	BOOT_RESOURCE_PAGE_TABLE,
	BOOT_RESOURCE_BOOT_PAYLOAD,
	BOOT_RESOURCE_RUNTIME_PAYLOAD,
	BOOT_RESOURCE_ARCH_PRIVATE0,
	BOOT_RESOURCE_ARCH_PRIVATE1,
	BOOT_RESOURCE_KIND_MAX = BOOT_RESOURCE_ARCH_PRIVATE1,
} boot_resource_kind_t;

typedef enum boot_resource_reclaim_policy {
	BOOT_RESOURCE_NEVER_RECLAIM,
	BOOT_RESOURCE_AFTER_BOOT_ENV_FINALIZE,
	BOOT_RESOURCE_AFTER_SECONDARY_PROCESSOR_STARTUP,
} boot_resource_reclaim_policy_t;

typedef struct boot_resource_record {
	uint64_t resource_id;
	uintptr_t physical_start;
	uint64_t page_count;
	boot_resource_kind_t kind;
	boot_resource_reclaim_policy_t reclaim_policy;
	bool released;
} boot_resource_record_t;

typedef enum boot_resource_release_stage {
	BOOT_RESOURCE_RELEASE_BOOT_ENV_FINALIZED,
	BOOT_RESOURCE_RELEASE_SECONDARY_PROCESSOR_STARTUP,
} boot_resource_release_stage_t;

typedef int (*boot_memory_entry_callback_t)(void *callback_private,
	const boot_memory_entry_t *entry);

typedef struct boot_memory_query_ops {
	int (*for_each)(boot_query_scope_t *scope,
		boot_memory_entry_callback_t callback,
		void *callback_private);
} boot_memory_query_ops_t;

typedef int (*boot_memory_consumer_t)(void *consumer_private,
	const boot_memory_query_ops_t *queries,
	boot_query_scope_t *scope);

typedef struct boot_env_provider_ops {
	int (*prepare_memory)(void *provider_private);
	int (*for_each_memory)(void *provider_private,
		boot_memory_entry_callback_t callback,
		void *callback_private);
} boot_env_provider_ops_t;

typedef struct boot_page_allocator_ops {
	int (*allocate_below)(void *allocator_private, uintptr_t max_address,
		uint64_t page_count, boot_resource_kind_t kind,
		boot_resource_reclaim_policy_t reclaim_policy,
		uintptr_t *out_physical);
	int (*allocate_at)(void *allocator_private, uintptr_t physical_start,
		uint64_t page_count, boot_resource_kind_t kind,
		boot_resource_reclaim_policy_t reclaim_policy);
} boot_page_allocator_ops_t;

typedef int (*boot_page_allocator_consumer_t)(void *consumer_private,
	const boot_page_allocator_ops_t *allocator, void *allocator_private);

typedef struct boot_firmware_table_query_ops {
	int (*find)(boot_query_scope_t *scope,
		boot_firmware_table_kind_t kind,
		boot_firmware_table_view_t *out_view);
} boot_firmware_table_query_ops_t;

typedef int (*boot_firmware_table_consumer_t)(void *consumer_private,
	const boot_firmware_table_query_ops_t *queries,
	boot_query_scope_t *scope);

typedef struct boot_env_begin_input {
	uintptr_t kernel_image_start;
	uint64_t kernel_image_page_count;
	const char *command_line;
	size_t command_line_length;
	uintptr_t command_line_physical;
	uint64_t command_line_page_count;
	const void *boot_payload;
	size_t boot_payload_length;
	uintptr_t boot_payload_physical;
	uint64_t boot_payload_page_count;
	const void *runtime_payload;
	size_t runtime_payload_length;
	uintptr_t runtime_payload_physical;
	uint64_t runtime_payload_page_count;
	boot_firmware_table_kind_t firmware_table_kind;
	const void *firmware_table;
	uintptr_t firmware_table_physical;
	size_t firmware_table_length;
	uint64_t firmware_table_page_count;
	uintptr_t final_memory_map_physical;
	uint64_t final_memory_map_page_count;
	boot_env_requirements_t requirements;
	uint64_t provider_capabilities;
	uint64_t architecture_prerequisites;
	uint64_t architecture_prerequisite_mask;
	const boot_env_provider_ops_t *provider_ops;
	const void *provider_private;
	size_t provider_private_size;
	const boot_page_allocator_ops_t *page_allocator_ops;
} boot_env_begin_input_t;

int boot_env_begin(const boot_env_begin_input_t *input);
int boot_env_publish_bootstrap_mapping(const boot_mapping_range_t *ranges,
	size_t range_count);
const char *boot_env_command_line(size_t *out_length);
int boot_env_boot_payload_view(boot_payload_view_t *out_view);
int boot_env_runtime_payload_view(boot_payload_view_t *out_view);
int boot_env_with_firmware_tables(boot_firmware_table_consumer_t consume,
	void *consumer_private);
int boot_env_with_memory_entries(boot_memory_consumer_t consume,
	void *consumer_private);
int boot_env_with_page_allocator(boot_page_allocator_consumer_t consume,
	void *consumer_private);
typedef int (*boot_completion_consumer_t)(void *consumer_private);

int boot_env_complete_bootstrap_address_space(
	boot_completion_consumer_t complete, void *consumer_private);
int boot_env_complete_canonical_physical_mapping(
	boot_completion_consumer_t complete, void *consumer_private);
int boot_env_complete_all_manageable_memory(
	boot_completion_consumer_t complete, void *consumer_private);
int boot_env_complete_deferred_reclaim(
	boot_completion_consumer_t complete, void *consumer_private);
int boot_env_finalize(void);
int boot_env_resource_register(uintptr_t physical_start, uint64_t page_count,
	boot_resource_kind_t kind,
	boot_resource_reclaim_policy_t reclaim_policy,
	uint64_t *out_resource_id);
int boot_env_seal_allocations(void);
bool boot_env_allocations_sealed(void);
int boot_env_provider_milestone_complete(uint64_t milestone);
const boot_resource_record_t *boot_env_resource_find(uint64_t resource_id);
const boot_resource_record_t *boot_env_resource_find_kind(
	boot_resource_kind_t kind);
int boot_resource_release(uint64_t resource_id,
	boot_resource_release_stage_t stage);
int boot_resource_promote_never_reclaim(uint64_t resource_id,
	boot_resource_release_stage_t stage);

#ifdef ZERO_HOST_TEST
void boot_env_test_reset(void);
int boot_env_test_find_firmware_table(boot_query_scope_t *scope,
	boot_firmware_table_kind_t kind,
	boot_firmware_table_view_t *out_view);
int boot_env_test_for_each_memory(boot_query_scope_t *scope,
	boot_memory_entry_callback_t callback,
	void *callback_private);
size_t boot_env_test_resource_count(void);
const boot_resource_record_t *boot_env_test_resource(size_t index);
#endif

#include_next <boot/environment.h>
