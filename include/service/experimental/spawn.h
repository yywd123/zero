#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zero/abi.h>
#include <zero/experimental/native_image.h>
#include <service/experimental/contract_identity.h>

#define ZERO_EXPERIMENTAL_SPAWN_API_EPOCH 1U
#define SPAWN_MAX_CAP_INSTALLS 8U
#define SPAWN_LEDGER_CAPACITY \
	(ZERO_EXPERIMENTAL_NATIVE_IMAGE_MAX_SEGMENTS + SPAWN_MAX_CAP_INSTALLS + 4U)

typedef enum spawn_status {
	SPAWN_OK = 0,
	SPAWN_INVALID_ARGUMENT = 1,
	SPAWN_NOT_SUPPORTED = 2,
	SPAWN_MOVE_REJECTED = 3,
	SPAWN_BACKEND_ERROR = 4,
	SPAWN_ROLLBACK_ERROR = 5,
	SPAWN_POST_START_ERROR = 6,
	SPAWN_BAD_STATE = 7,
	SPAWN_IN_PROGRESS = 8,
} spawn_status_t;

enum {
	SPAWN_OPERATION_COMPLETE = 0,
	SPAWN_OPERATION_PENDING = 1,
};

typedef enum spawn_stage {
	SPAWN_STAGE_NONE = 0,
	SPAWN_STAGE_PROCESS = 1,
	SPAWN_STAGE_SEGMENT = 2,
	SPAWN_STAGE_STACK = 3,
	SPAWN_STAGE_BOOTSTRAP = 4,
	SPAWN_STAGE_THREAD = 5,
	SPAWN_STAGE_START = 6,
	SPAWN_STAGE_POST_START = 7,
} spawn_stage_t;

typedef enum spawn_resource_type {
	SPAWN_RESOURCE_PROCESS = 1,
	SPAWN_RESOURCE_SEGMENT = 2,
	SPAWN_RESOURCE_STACK = 3,
	SPAWN_RESOURCE_BOOTSTRAP = 4,
	SPAWN_RESOURCE_THREAD = 5,
	SPAWN_RESOURCE_CAP_BRANCH = 6,
} spawn_resource_type_t;

typedef enum spawn_cap_operation {
	SPAWN_CAP_DERIVE = 1,
	SPAWN_CAP_MOVE = 2,
} spawn_cap_operation_t;

typedef enum spawn_cap_source {
	SPAWN_CAP_SOURCE_HANDLE = 0,
	SPAWN_CAP_SOURCE_PROCESS_SELF = 1,
	SPAWN_CAP_SOURCE_THREAD_SELF = 2,
} spawn_cap_source_t;

typedef uint16_t spawn_object_type_t;

#define SPAWN_OBJECT_MEMORY ZERO_ABI_OBJECT_MEMORY_OBJECT
#define SPAWN_OBJECT_PROCESS ZERO_ABI_OBJECT_PROCESS
#define SPAWN_OBJECT_THREAD ZERO_ABI_OBJECT_THREAD
#define SPAWN_OBJECT_MEMORY_SLICE ZERO_ABI_OBJECT_MEMORY_SLICE
#define SPAWN_OBJECT_ENDPOINT ZERO_ABI_OBJECT_ENDPOINT
#define SPAWN_OBJECT_WAIT_TOKEN ZERO_ABI_OBJECT_WAIT_TOKEN
#define SPAWN_OBJECT_RESOURCE_DOMAIN ZERO_ABI_OBJECT_RESOURCE_DOMAIN

typedef struct spawn_cap_install {
	uint64_t source_handle;
	uint64_t rights;
	uint64_t bootstrap_tag;
	uint32_t capability_flags;
	uint16_t operation;
	uint16_t expected_object_type;
	uint16_t source;
	uint16_t reserved;
} spawn_cap_install_t;

typedef int (*spawn_prepare_start_t)(void *context, uint64_t process,
	uint64_t process_identity);
typedef int (*spawn_prepare_start_finish_t)(void *context);

typedef struct spawn_request {
	zero_experimental_contract_identity_t contract_identity;
	const void *image_bytes;
	size_t image_size;
	const zero_experimental_native_image_t *image;
	uint64_t audit_cookie;
	uint64_t stack_address;
	uint64_t stack_size;
	uint64_t stack_pointer;
	uint64_t bootstrap_address;
	const void *bootstrap_bytes;
	size_t bootstrap_size;
	uint64_t fs_base;
	const spawn_cap_install_t *cap_installs;
	uint32_t cap_install_count;
	spawn_prepare_start_t prepare_start;
	spawn_prepare_start_finish_t prepare_start_abort;
	spawn_prepare_start_finish_t prepare_start_commit;
	void *prepare_start_context;
} spawn_request_t;

typedef struct spawn_ops {
	int (*process_create)(void *context, uint64_t audit_cookie,
		uint64_t *out_process);
	int (*segment_create)(void *context, uint64_t process,
		const void *image_bytes, size_t image_size,
		const zero_experimental_native_image_segment_t *segment,
		uint64_t *out_local_handle);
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
		const spawn_cap_install_t *install, uint64_t *out_branch,
		uint64_t *out_child_handle);
	int (*cap_branch_commit)(void *context, uint64_t branch);
	int (*cap_branch_rollback)(void *context, uint64_t branch,
		bool *revoke_complete);
	int (*process_inspect)(void *context, uint64_t process,
		uint64_t *out_identity);
	int (*thread_start)(void *context, uint64_t thread);
	int (*process_terminate)(void *context, uint64_t process);
	int (*process_wait)(void *context, uint64_t process);
	int (*local_close)(void *context, spawn_resource_type_t type,
		uint64_t handle);
} spawn_ops_t;

typedef struct spawn_ledger_entry {
	uint64_t handle;
	spawn_resource_type_t type;
	bool occupied;
	bool rollback_revoke_complete;
} spawn_ledger_entry_t;

typedef enum spawn_transaction_state {
	SPAWN_TRANSACTION_UNINITIALIZED = 0,
	SPAWN_TRANSACTION_PROCESS_CREATE = 1,
	SPAWN_TRANSACTION_SEGMENT_CREATE = 2,
	SPAWN_TRANSACTION_STACK_CREATE = 3,
	SPAWN_TRANSACTION_BOOTSTRAP_CREATE = 4,
	SPAWN_TRANSACTION_THREAD_CREATE = 5,
	SPAWN_TRANSACTION_PROCESS_INSPECT = 6,
	SPAWN_TRANSACTION_PREPARE_START = 7,
	SPAWN_TRANSACTION_CAP_PREPARE = 8,
	SPAWN_TRANSACTION_CAP_PATCH = 9,
	SPAWN_TRANSACTION_BOOTSTRAP_FINALIZE = 10,
	SPAWN_TRANSACTION_THREAD_START = 11,
	SPAWN_TRANSACTION_PREPARE_COMMIT = 12,
	SPAWN_TRANSACTION_LOCAL_CLEANUP = 13,
	SPAWN_TRANSACTION_ROLLBACK_PREPARE_ABORT = 14,
	SPAWN_TRANSACTION_ROLLBACK_LOCAL_CLEANUP = 15,
	SPAWN_TRANSACTION_ROLLBACK_TERMINATE = 16,
	SPAWN_TRANSACTION_ROLLBACK_WAIT = 17,
	SPAWN_TRANSACTION_ROLLBACK_PROCESS_CLOSE = 18,
	SPAWN_TRANSACTION_COMPLETE = 19,
	SPAWN_TRANSACTION_FAILED = 20,
} spawn_transaction_state_t;

typedef struct spawn_result {
	zero_experimental_contract_identity_t contract_identity;
	uint64_t process_handle;
	uint64_t process_identity;
	uint64_t installed_capabilities[SPAWN_MAX_CAP_INSTALLS];
	uint32_t installed_capability_count;
	uint64_t cleanup_handles[SPAWN_LEDGER_CAPACITY];
	uint32_t cleanup_handle_count;
	spawn_stage_t failure_stage;
	int operation_error;
	int rollback_error;
	bool started;
	bool post_start_failure;
} spawn_result_t;

typedef struct spawn_transaction {
	spawn_ledger_entry_t ledger[SPAWN_LEDGER_CAPACITY];
	uint32_t ledger_count;
	spawn_request_t request;
	zero_experimental_native_image_t image;
	spawn_cap_install_t cap_installs[SPAWN_MAX_CAP_INSTALLS];
	spawn_ops_t ops;
	void *ops_context;
	spawn_transaction_state_t state;
	spawn_status_t terminal_status;
	spawn_result_t result;
	uint32_t segment_index;
	uint32_t cap_index;
	uint32_t cleanup_cursor;
	uint64_t process_handle;
	uint64_t bootstrap_handle;
	uint64_t thread_handle;
	bool process_created;
	bool terminate_accepted;
	bool process_waited;
	bool started;
	bool prepare_start_pending;
	spawn_prepare_start_finish_t prepare_start_abort;
	void *prepare_start_context;
	bool installs_copied;
	bool begun;
	bool finished;
} spawn_transaction_t;

void spawn_transaction_init(spawn_transaction_t *transaction);
spawn_status_t spawn_transaction_begin(spawn_transaction_t *transaction,
	const spawn_request_t *request, const spawn_ops_t *ops,
	void *ops_context);
spawn_status_t spawn_transaction_step(spawn_transaction_t *transaction,
	spawn_result_t *out_result);
spawn_status_t spawn_transaction_run(spawn_transaction_t *transaction,
	const spawn_request_t *request, const spawn_ops_t *ops,
	void *ops_context, spawn_result_t *out_result);
spawn_status_t spawn_transaction_cleanup_local(
	spawn_transaction_t *transaction, const spawn_ops_t *ops,
	void *ops_context);
void spawn_result_mark_post_start_failure(spawn_result_t *result,
	int error);
int spawn_result_close_process(spawn_result_t *result,
	const spawn_ops_t *ops, void *ops_context);
