#pragma once

#define FORMATTED_MESSAGE_RECORD_CAPACITY 128U

typedef enum formatted_message_id {
	FORMATTED_MESSAGE_BOOT_MEMORY_SUMMARY = 0x100,
	FORMATTED_MESSAGE_BOOT_TOPOLOGY_SUMMARY,
	FORMATTED_MESSAGE_BOOT_CACHE_SUMMARY,
	FORMATTED_MESSAGE_BOOT_PCI_SUMMARY,
	FORMATTED_MESSAGE_BOOT_ACPI_TABLE_SUMMARY,
	FORMATTED_MESSAGE_BOOT_DMAR_SUMMARY,
	FORMATTED_MESSAGE_BOOT_IOMMU_SUMMARY,
	FORMATTED_MESSAGE_BOOT_VTD_PLAN_SUMMARY,
	FORMATTED_MESSAGE_BOOT_VTD_UNIT_IDENTITY,
	FORMATTED_MESSAGE_BOOT_VTD_UNIT_CAPABILITIES,
	FORMATTED_MESSAGE_BOOT_VTD_RECEIPT_ROOT,
	FORMATTED_MESSAGE_BOOT_VTD_RECEIPT_TRANSLATION,
	FORMATTED_MESSAGE_BOOT_PLATFORM_SUMMARY,
} formatted_message_id_t;

typedef enum formatted_message_source {
	FORMATTED_MESSAGE_SOURCE_BOOT = 1,
} formatted_message_source_t;

typedef enum formatted_iommu_implementation {
	FORMATTED_IOMMU_ABSENT,
	FORMATTED_IOMMU_TOPOLOGY_ONLY,
	FORMATTED_IOMMU_TOPOLOGY_REJECTED,
	FORMATTED_IOMMU_CAPABILITY_ONLY,
	FORMATTED_IOMMU_CAPABILITY_REJECTED,
	FORMATTED_IOMMU_DENY_ALL,
} formatted_iommu_implementation_t;

typedef enum formatted_iommu_translation {
	FORMATTED_IOMMU_TRANSLATION_UNSUPPORTED,
	FORMATTED_IOMMU_TRANSLATION_DISABLED,
	FORMATTED_IOMMU_TRANSLATION_ENABLED,
	FORMATTED_IOMMU_TRANSLATION_UNKNOWN,
} formatted_iommu_translation_t;

typedef enum formatted_vtd_plan_state {
	FORMATTED_VTD_PLAN_ABSENT,
	FORMATTED_VTD_PLAN_READY,
	FORMATTED_VTD_PLAN_ACTIVE,
	FORMATTED_VTD_PLAN_REJECTED_CACHE_MAINTENANCE,
	FORMATTED_VTD_PLAN_REJECTED_UNSUPPORTED,
} formatted_vtd_plan_state_t;

typedef struct formatted_message_record {
	uint64_t sequence;
	uint32_t message;
	uint32_t source;
	uint32_t flags;
	uint64_t arguments[4];
	uint64_t integrity;
} formatted_message_record_t;

typedef struct formatted_message_record_snapshot {
	uint64_t first_available_sequence;
	uint64_t first_sequence;
	uint64_t next_sequence;
	uint64_t dropped_records;
	uint64_t overwritten_records;
	size_t copied_records;
	size_t missing_records;
	bool truncated;
} formatted_message_record_snapshot_t;

bool formatted_message_record_publish(formatted_message_id_t message,
	formatted_message_source_t source, uint32_t flags, uint64_t argument0,
	uint64_t argument1, uint64_t argument2, uint64_t argument3);
uint64_t formatted_message_record_integrity(
	const formatted_message_record_t *record);
formatted_message_record_snapshot_t formatted_message_record_snapshot(
	formatted_message_record_t *records, size_t capacity);

#ifdef ZERO_HOST_TEST
void formatted_message_record_test_reset(void);
uint64_t formatted_message_record_test_reserve_incomplete(void);
#endif
