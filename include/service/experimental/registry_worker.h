#pragma once

#include <service/experimental/registry_api.h>
#include <service/experimental/registry.h>

enum registry_worker_result {
	REGISTRY_WORKER_OK = 0,
	REGISTRY_WORKER_AGAIN = 1,
	REGISTRY_WORKER_CLOSED = 2,
	REGISTRY_WORKER_FAILED = 3,
};

typedef struct registry_worker_backend {
	int (*endpoint_send)(void *context, uint64_t endpoint_handle,
		const void *inline_bytes, uint32_t inline_size);
	int (*capability_derive)(void *context, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t rights, uint32_t flags,
		uint64_t *out_target_handle);
	int (*capability_close)(void *context, uint64_t target_install_capability,
		uint64_t handle);
	int (*capability_branch_prepare)(void *context, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t rights, uint32_t flags,
		uint64_t *out_branch, uint64_t *out_target_handle);
	int (*capability_branch_commit)(void *context, uint64_t branch);
	int (*capability_branch_rollback)(void *context, uint64_t branch);
	int (*result_slice_create)(void *context, const void *bytes, size_t size,
		uint64_t *out_source_handle);
	int (*result_slice_seal)(void *context, uint64_t source_handle);
	int (*result_slice_install)(void *context, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t *out_target_handle);
	int (*result_slice_install_prepare)(void *context, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t *out_branch,
		uint64_t *out_target_handle);
} registry_worker_backend_t;

typedef struct registry_worker_rescan_result {
	uint64_t client_handle;
	uint64_t snapshot_sequence;
	uint64_t next_cursor;
	uint64_t epoch;
	uint32_t record_count;
	uint32_t wire_size;
} registry_worker_rescan_result_t;

typedef struct registry_worker_rescan_tx {
	registry_rescan_tx_t cursor;
	uint64_t capability_branch;
	registry_status_t cleanup_status;
	bool cursor_committed;
	bool rollback_pending;
	bool active;
} registry_worker_rescan_tx_t;

int registry_worker_drain_watch(registry_t *registry,
	uint64_t watch_identity, const registry_worker_backend_t *backend,
	void *backend_context, uint32_t budget, uint32_t *out_sent);
registry_status_t registry_worker_connect(registry_t *registry,
	registry_connect_tx_t *transaction,
	const registry_worker_backend_t *backend, void *backend_context,
	uint64_t *out_client_handle, uint64_t *out_generation);
registry_status_t registry_worker_rescan(registry_t *registry,
	uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
	uint64_t cursor, uint64_t expected_epoch,
	const registry_worker_backend_t *backend, void *backend_context,
	uint8_t wire_buffer[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX],
	registry_worker_rescan_result_t *out_result);
registry_status_t registry_worker_rescan_prepare(registry_t *registry,
	uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
	uint64_t cursor, uint64_t expected_epoch,
	const registry_worker_backend_t *backend, void *backend_context,
	uint8_t wire_buffer[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX],
	registry_worker_rescan_tx_t *transaction,
	registry_worker_rescan_result_t *out_result);
registry_status_t registry_worker_rescan_commit(registry_t *registry,
	const registry_worker_backend_t *backend, void *backend_context,
	registry_worker_rescan_tx_t *transaction);
void registry_worker_rescan_abort(registry_t *registry,
	const registry_worker_backend_t *backend, void *backend_context,
	registry_worker_rescan_tx_t *transaction);
