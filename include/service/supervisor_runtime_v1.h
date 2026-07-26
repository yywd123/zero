#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <service/registry_v1.h>
#include <zero/abi.h>

#define SUPERVISOR_RUNTIME_V1_MAX_SLOTS 8U
#define SUPERVISOR_RUNTIME_V1_MAX_HANDLES 32U

typedef enum supervisor_runtime_v1_state {
	SUPERVISOR_RUNTIME_V1_SPAWNING = 1,
	SUPERVISOR_RUNTIME_V1_RUNNING_UNPUBLISHED = 2,
	SUPERVISOR_RUNTIME_V1_RUNNING_PUBLISHED = 3,
	SUPERVISOR_RUNTIME_V1_STABLE = 4,
	SUPERVISOR_RUNTIME_V1_WAITING_DEAD = 5,
	SUPERVISOR_RUNTIME_V1_RECONCILING = 6,
	SUPERVISOR_RUNTIME_V1_BACKOFF = 7,
	SUPERVISOR_RUNTIME_V1_FAILED = 8,
	SUPERVISOR_RUNTIME_V1_STOPPED = 9,
} supervisor_runtime_v1_state_t;

typedef enum supervisor_runtime_v1_op_result {
	SUPERVISOR_RUNTIME_V1_OP_COMPLETE = 0,
	SUPERVISOR_RUNTIME_V1_OP_IDLE = 1,
	SUPERVISOR_RUNTIME_V1_OP_PENDING = 2,
} supervisor_runtime_v1_op_result_t;

typedef enum supervisor_runtime_v1_status {
	SUPERVISOR_RUNTIME_V1_OK = 0,
	SUPERVISOR_RUNTIME_V1_INVALID_ARGUMENT = 1,
	SUPERVISOR_RUNTIME_V1_BAD_STATE = 2,
	SUPERVISOR_RUNTIME_V1_STALE_COMPLETION = 3,
} supervisor_runtime_v1_status_t;

typedef struct supervisor_runtime_v1_token {
	uint32_t slot;
	uint32_t incarnation;
} supervisor_runtime_v1_token_t;

typedef struct supervisor_runtime_v1_listener_plan {
	uint64_t previous_generation;
	uint64_t generation;
	bool redirect_old_sessions;
} supervisor_runtime_v1_listener_plan_t;

typedef struct supervisor_runtime_v1_spawn_request {
	supervisor_runtime_v1_token_t token;
	uint64_t service_cookie;
	uint64_t enrollment_identity;
	uint64_t instance_nonce;
	supervisor_runtime_v1_listener_plan_t listener_plan;
} supervisor_runtime_v1_spawn_request_t;

typedef struct supervisor_runtime_v1_spawn_result {
	uint64_t process_handle;
	uint64_t process_identity;
	uint64_t handles[SUPERVISOR_RUNTIME_V1_MAX_HANDLES];
	uint32_t handle_count;
	bool started;
} supervisor_runtime_v1_spawn_result_t;

typedef struct supervisor_runtime_v1_ops {
	int (*spawn)(void *context,
		const supervisor_runtime_v1_spawn_request_t *request,
		supervisor_runtime_v1_spawn_result_t *out_result);
	/* Must be a nonblocking probe or an asynchronous registration. */
	int (*process_wait_poll)(void *context, uint64_t process_handle,
		supervisor_runtime_v1_token_t token,
		syscall_process_exit_record_t *out_record);
	int (*process_terminate)(void *context, uint64_t process_handle);
	int (*registry_provider_dead)(void *context, uint64_t enrollment_identity,
		uint32_t reason);
	int (*registry_unenroll)(void *context, uint64_t enrollment_identity);
	int (*close_handle)(void *context, uint64_t handle);
	/* Takes ownership of every valid process carried by a stale completion. */
	void (*orphan_reconcile)(void *context,
		const supervisor_runtime_v1_spawn_result_t *result);
	uint64_t (*monotonic_now_ns)(void *context);
} supervisor_runtime_v1_ops_t;

typedef struct supervisor_runtime_v1_config {
	uint32_t slot_count;
	uint32_t restart_budget;
	uint64_t base_backoff_ns;
	uint64_t maximum_backoff_ns;
	uint64_t stable_after_ns;
	uint64_t enrollment_identity_seed;
	uint64_t nonce_seed;
} supervisor_runtime_v1_config_t;

typedef struct supervisor_runtime_v1_slot {
	supervisor_runtime_v1_state_t state;
	uint32_t incarnation;
	uint32_t death_reason;
	uint64_t service_cookie;
	uint64_t enrollment_identity;
	uint64_t instance_nonce;
	uint64_t process_handle;
	uint64_t process_identity;
	uint64_t handles[SUPERVISOR_RUNTIME_V1_MAX_HANDLES];
	uint32_t handle_count;
	uint32_t close_cursor;
	uint64_t published_at_ns;
	uint64_t restart_at_ns;
	uint64_t listener_generation;
	uint64_t previous_listener_generation;
	syscall_process_exit_record_t exit_record;
	supervisor_v1_t backoff;
	int last_error;
	bool occupied;
	bool spawn_pending;
	bool wait_pending;
	bool exit_recorded;
	bool terminate_requested;
	bool provider_dead_done;
	bool unenroll_done;
	bool stop_requested;
} supervisor_runtime_v1_slot_t;

typedef struct supervisor_runtime_v1 {
	supervisor_runtime_v1_slot_t slots[SUPERVISOR_RUNTIME_V1_MAX_SLOTS];
	supervisor_runtime_v1_ops_t ops;
	void *ops_context;
	uint32_t slot_count;
	uint32_t poll_cursor;
	uint32_t restart_budget;
	uint64_t base_backoff_ns;
	uint64_t maximum_backoff_ns;
	uint64_t stable_after_ns;
	uint64_t next_enrollment_identity;
	uint64_t next_nonce;
} supervisor_runtime_v1_t;

supervisor_runtime_v1_status_t supervisor_runtime_v1_init(
	supervisor_runtime_v1_t *runtime,
	const supervisor_runtime_v1_config_t *config,
	const supervisor_runtime_v1_ops_t *ops, void *ops_context);
supervisor_runtime_v1_status_t supervisor_runtime_v1_start(
	supervisor_runtime_v1_t *runtime, uint32_t slot, uint64_t service_cookie,
	supervisor_runtime_v1_token_t *out_token);
supervisor_runtime_v1_status_t supervisor_runtime_v1_stop(
	supervisor_runtime_v1_t *runtime, supervisor_runtime_v1_token_t token);
supervisor_runtime_v1_status_t supervisor_runtime_v1_fault(
	supervisor_runtime_v1_t *runtime, supervisor_runtime_v1_token_t token,
	uint32_t reason);
supervisor_runtime_v1_status_t supervisor_runtime_v1_mark_published(
	supervisor_runtime_v1_t *runtime, supervisor_runtime_v1_token_t token);
supervisor_runtime_v1_status_t supervisor_runtime_v1_spawn_complete(
	supervisor_runtime_v1_t *runtime, supervisor_runtime_v1_token_t token,
	int operation_error, const supervisor_runtime_v1_spawn_result_t *result);
supervisor_runtime_v1_status_t supervisor_runtime_v1_wait_complete(
	supervisor_runtime_v1_t *runtime, supervisor_runtime_v1_token_t token,
	int operation_error, const syscall_process_exit_record_t *record);
supervisor_runtime_v1_status_t supervisor_runtime_v1_step(
	supervisor_runtime_v1_t *runtime, uint32_t slot, bool *out_progressed);
supervisor_runtime_v1_status_t supervisor_runtime_v1_poll(
	supervisor_runtime_v1_t *runtime, uint32_t budget, uint32_t *out_progressed);
supervisor_runtime_v1_status_t supervisor_runtime_v1_listener_plan(
	const supervisor_runtime_v1_t *runtime, supervisor_runtime_v1_token_t token,
	supervisor_runtime_v1_listener_plan_t *out_plan);
