#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <service/native_image_v1.h>

#define SPAWN_V1_MAX_CAP_INSTALLS 8U
#define SPAWN_V1_LEDGER_CAPACITY \
	(NATIVE_IMAGE_V1_MAX_SEGMENTS + SPAWN_V1_MAX_CAP_INSTALLS + 4U)

typedef enum spawn_v1_status {
	SPAWN_V1_OK = 0,
	SPAWN_V1_INVALID_ARGUMENT = 1,
	SPAWN_V1_NOT_SUPPORTED = 2,
	SPAWN_V1_MOVE_REJECTED = 3,
	SPAWN_V1_BACKEND_ERROR = 4,
	SPAWN_V1_ROLLBACK_ERROR = 5,
	SPAWN_V1_POST_START_ERROR = 6,
	SPAWN_V1_BAD_STATE = 7,
} spawn_v1_status_t;

typedef enum spawn_v1_stage {
	SPAWN_V1_STAGE_NONE = 0,
	SPAWN_V1_STAGE_PROCESS = 1,
	SPAWN_V1_STAGE_SEGMENT = 2,
	SPAWN_V1_STAGE_STACK = 3,
	SPAWN_V1_STAGE_BOOTSTRAP = 4,
	SPAWN_V1_STAGE_THREAD = 5,
	SPAWN_V1_STAGE_START = 6,
	SPAWN_V1_STAGE_POST_START = 7,
} spawn_v1_stage_t;

typedef enum spawn_v1_resource_type {
	SPAWN_V1_RESOURCE_PROCESS = 1,
	SPAWN_V1_RESOURCE_SEGMENT = 2,
	SPAWN_V1_RESOURCE_STACK = 3,
	SPAWN_V1_RESOURCE_BOOTSTRAP = 4,
	SPAWN_V1_RESOURCE_THREAD = 5,
	SPAWN_V1_RESOURCE_CAP_BRANCH = 6,
} spawn_v1_resource_type_t;

typedef enum spawn_v1_cap_operation {
	SPAWN_V1_CAP_DERIVE = 1,
	SPAWN_V1_CAP_MOVE = 2,
} spawn_v1_cap_operation_t;

typedef enum spawn_v1_cap_source {
	SPAWN_V1_CAP_SOURCE_HANDLE = 0,
	SPAWN_V1_CAP_SOURCE_PROCESS_SELF = 1,
	SPAWN_V1_CAP_SOURCE_THREAD_SELF = 2,
} spawn_v1_cap_source_t;

typedef enum spawn_v1_object_type {
	SPAWN_V1_OBJECT_MEMORY = 1,
	SPAWN_V1_OBJECT_PROCESS = 2,
	SPAWN_V1_OBJECT_THREAD = 3,
	SPAWN_V1_OBJECT_MEMORY_SLICE = 4,
	SPAWN_V1_OBJECT_ENDPOINT = 5,
	SPAWN_V1_OBJECT_WAIT_TOKEN = 6,
	SPAWN_V1_OBJECT_RESOURCE_DOMAIN = 7,
} spawn_v1_object_type_t;

typedef struct spawn_v1_cap_install {
	uint64_t source_handle;
	uint64_t rights;
	uint64_t bootstrap_tag;
	uint32_t capability_flags;
	uint16_t operation;
	uint16_t expected_object_type;
	uint16_t source;
	uint16_t reserved;
} spawn_v1_cap_install_t;

typedef struct spawn_v1_request {
	const void *image_bytes;
	size_t image_size;
	const native_image_v1_t *image;
	uint64_t audit_cookie;
	uint64_t stack_address;
	uint64_t stack_size;
	uint64_t stack_pointer;
	uint64_t bootstrap_address;
	const void *bootstrap_bytes;
	size_t bootstrap_size;
	uint64_t fs_base;
	const spawn_v1_cap_install_t *cap_installs;
	uint32_t cap_install_count;
} spawn_v1_request_t;

typedef struct spawn_v1_ops {
	int (*process_create)(void *context, uint64_t audit_cookie,
		uint64_t *out_process);
	int (*segment_create)(void *context, uint64_t process,
		const void *image_bytes, size_t image_size,
		const native_image_v1_segment_t *segment, uint64_t *out_local_handle);
	int (*stack_create)(void *context, uint64_t process, uint64_t address,
		uint64_t size, uint64_t *out_local_handle);
	int (*bootstrap_create)(void *context, uint64_t process, uint64_t address,
		const void *bytes, size_t size, uint64_t *out_local_handle);
	int (*bootstrap_patch)(void *context, uint64_t local_handle,
		size_t offset, uint64_t value);
	int (*bootstrap_finalize)(void *context, uint64_t process,
		uint64_t local_handle, uint64_t address, size_t size);
	int (*thread_create)(void *context, uint64_t process, uint64_t entry_point,
		uint64_t stack_pointer, uint64_t stack_address, uint64_t stack_size,
		uint64_t bootstrap_address, size_t bootstrap_size, uint64_t fs_base,
		uint64_t *out_thread);
	int (*cap_install_prepare)(void *context, uint64_t process, uint64_t thread,
		const spawn_v1_cap_install_t *install, uint64_t *out_branch,
		uint64_t *out_child_handle);
	int (*cap_branch_commit)(void *context, uint64_t branch);
	int (*cap_branch_rollback)(void *context, uint64_t branch,
		bool *revoke_complete);
	int (*process_inspect)(void *context, uint64_t process,
		uint64_t *out_identity);
	int (*thread_start)(void *context, uint64_t thread);
	int (*process_terminate)(void *context, uint64_t process);
	int (*process_wait)(void *context, uint64_t process);
	int (*local_close)(void *context, spawn_v1_resource_type_t type,
		uint64_t handle);
} spawn_v1_ops_t;

typedef struct spawn_v1_ledger_entry {
	uint64_t handle;
	spawn_v1_resource_type_t type;
	bool occupied;
	bool rollback_revoke_complete;
} spawn_v1_ledger_entry_t;

typedef struct spawn_v1_transaction {
	spawn_v1_ledger_entry_t ledger[SPAWN_V1_LEDGER_CAPACITY];
	uint32_t ledger_count;
	uint64_t process_handle;
	bool process_created;
	bool terminate_accepted;
	bool process_waited;
	bool started;
	bool finished;
} spawn_v1_transaction_t;

typedef struct spawn_v1_result {
	uint64_t process_handle;
	uint64_t process_identity;
	uint64_t installed_capabilities[SPAWN_V1_MAX_CAP_INSTALLS];
	uint32_t installed_capability_count;
	uint64_t cleanup_handles[SPAWN_V1_LEDGER_CAPACITY];
	uint32_t cleanup_handle_count;
	spawn_v1_stage_t failure_stage;
	int operation_error;
	int rollback_error;
	bool started;
	bool post_start_failure;
} spawn_v1_result_t;

void spawn_v1_transaction_init(spawn_v1_transaction_t *transaction);
spawn_v1_status_t spawn_v1_transaction_run(spawn_v1_transaction_t *transaction,
	const spawn_v1_request_t *request, const spawn_v1_ops_t *ops,
	void *ops_context, spawn_v1_result_t *out_result);
spawn_v1_status_t spawn_v1_transaction_cleanup_local(
	spawn_v1_transaction_t *transaction, const spawn_v1_ops_t *ops,
	void *ops_context);
void spawn_v1_result_mark_post_start_failure(spawn_v1_result_t *result,
	int error);
int spawn_v1_result_close_process(spawn_v1_result_t *result,
	const spawn_v1_ops_t *ops, void *ops_context);
