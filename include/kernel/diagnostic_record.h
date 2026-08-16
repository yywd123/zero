#pragma once

#define DIAGNOSTIC_RECORD_CAPACITY 256U

typedef enum diagnostic_event {
	DIAGNOSTIC_EVENT_BOOT_KERNEL_ENTER = 0x100,
	DIAGNOSTIC_EVENT_BOOT_MEMORY_READY,
	DIAGNOSTIC_EVENT_BOOT_GUARDED_STACK,
	DIAGNOSTIC_EVENT_BOOT_ACPI_READY,
	DIAGNOSTIC_EVENT_BOOT_BSP_DIAGNOSTIC_READY,
	DIAGNOSTIC_EVENT_BOOT_RUNTIME_READY,
	DIAGNOSTIC_EVENT_PRODUCTION_INIT_BEGIN,
	DIAGNOSTIC_EVENT_PRODUCTION_READY,

	DIAGNOSTIC_EVENT_VTD_ACTIVATION_BEGIN = 0x200,
	DIAGNOSTIC_EVENT_VTD_PREFLIGHT_COMPLETE,
	DIAGNOSTIC_EVENT_VTD_TABLES_PUBLISHED,
	DIAGNOSTIC_EVENT_VTD_FAULT_READY,
	DIAGNOSTIC_EVENT_VTD_ROOT_COMMITTED,
	DIAGNOSTIC_EVENT_VTD_POLL_BEGIN,
	DIAGNOSTIC_EVENT_VTD_POLL_COMPLETE,
	DIAGNOSTIC_EVENT_VTD_TRANSLATION_COMMAND,
	DIAGNOSTIC_EVENT_VTD_ACTIVE,
	DIAGNOSTIC_EVENT_VTD_FAILED,
} diagnostic_event_t;

enum {
	DIAGNOSTIC_RECORD_FLAG_PERCPU_UNAVAILABLE = 1U << 0,
	DIAGNOSTIC_RECORD_FLAG_TIMESTAMP_UNAVAILABLE = 1U << 1,
	DIAGNOSTIC_RECORD_FLAG_WIDTH_32 = 1U << 2,
	DIAGNOSTIC_RECORD_FLAG_WIDTH_64 = 1U << 3,
};

typedef struct diagnostic_record {
	uint64_t sequence;
	uint32_t event;
	int32_t status;
	uint32_t flags;
	uint64_t arguments[4];
	uint64_t integrity;
} diagnostic_record_t;

typedef struct diagnostic_record_snapshot {
	uint64_t first_sequence;
	uint64_t next_sequence;
	uint64_t dropped_records;
	size_t copied_records;
	size_t missing_records;
	bool truncated;
} diagnostic_record_snapshot_t;

bool diagnostic_record_publish(diagnostic_event_t event, int status,
	uint32_t flags, uint64_t argument0, uint64_t argument1,
	uint64_t argument2, uint64_t argument3);
uint64_t diagnostic_record_integrity(const diagnostic_record_t *record);
diagnostic_record_snapshot_t diagnostic_record_snapshot(
	diagnostic_record_t *records, size_t capacity);

#ifdef ZERO_HOST_TEST
void diagnostic_record_test_reset(void);
uint64_t diagnostic_record_test_reserve_incomplete(void);
#endif
