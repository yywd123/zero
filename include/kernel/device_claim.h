#pragma once

#include <kernel/device_discovery_object.h>
#include <kernel/process.h>
#include <kernel/wait.h>
#include <kernel/device_claim_profile.h>
#include <kernel/device_claim_manifest.h>

struct wait_operation;

#define DEVICE_CLAIM_MAX_TRANSACTIONS 8U
#define DEVICE_CLAIM_MAX_RECEIPTS 16U
#define DEVICE_CLAIM_MAX_RECORD_BYTES 16384U
#define DEVICE_CLAIM_MAX_PROPOSAL_TTL_NS UINT64_C(5000000000)

typedef enum {
	DEVICE_CLAIM_BUILDING,
	DEVICE_CLAIM_PREPARED,
	DEVICE_CLAIM_COMMITTING,
	DEVICE_CLAIM_COMMITTED,
	DEVICE_CLAIM_ABORTED,
	DEVICE_CLAIM_REVOKING,
	DEVICE_CLAIM_TERMINAL_RELEASED,
	DEVICE_CLAIM_TERMINAL_QUARANTINED,
	DEVICE_CLAIM_TERMINAL_REMOVED,
} device_claim_state_t;

typedef struct device_claim_transaction {
	volatile uint32_t references;
	device_discovery_catalog_object_t *catalog;
	device_claim_profile_snapshot_t profile;
	zero_experimental_device_identity_t proposal_identity;
	zero_experimental_device_identity_t manifest_identity;
	uint64_t target_process_identity;
	process_t *target_process;
	uint64_t expiry_ns;
	cap_handle_t proposal_handle;
	cap_handle_t initial_receipt_handle;
	uint64_t state_sequence;
	volatile uint32_t snapshot_sequence;
	raw_spinlock_t state_wait_lock;
	list_node_t state_waiters;
	uint32_t state;
	uint32_t commit_errno;
	uint32_t cleanup_errno;
	uint32_t revoke_reason;
	zero_experimental_device_identity_t reserved_claim_identity;
	zero_experimental_device_identity_t claim_identity;
	uint64_t committed_timestamp_ns;
	uint64_t terminal_timestamp_ns;
	bool state_notification_pending;
	bool target_release_pending;
	uint32_t proposal_record_bytes;
	alignas(8) uint8_t proposal_records[DEVICE_CLAIM_MAX_RECORD_BYTES];
	device_claim_manifest_plan_t manifest;
	capability_publication_reservation_set_t reservations;
	bool indexed;
	uint8_t pool_slot;
} device_claim_transaction_t;

typedef struct device_claim_proposal_object {
	kobject_t object;
	device_claim_transaction_t *transaction;
	capability_dependency_t close_dependency;
	uint8_t pool_slot;
} device_claim_proposal_object_t;

typedef struct device_claim_receipt_object {
	kobject_t object;
	device_claim_transaction_t *transaction;
	struct wait_operation *state_wait_operation;
	uint8_t pool_slot;
} device_claim_receipt_object_t;

int device_claim_transaction_create(device_discovery_catalog_object_t *catalog,
	const device_claim_profile_snapshot_t *profile,
	uint64_t target_process_identity, uint64_t expiry_ns,
	device_claim_transaction_t **out_transaction);
int device_claim_transaction_create_objects(device_claim_transaction_t *transaction,
	device_claim_proposal_object_t **out_proposal,
	device_claim_receipt_object_t **out_receipt);
int device_claim_transaction_publish_prepared(
	device_claim_transaction_t *transaction, cap_handle_t proposal_handle,
	cap_handle_t receipt_handle, const void *proposal_records,
	uint32_t proposal_record_bytes);
int device_claim_capability_publish(capability_table_t *manager_table,
	capability_table_t *owner_table, device_claim_transaction_t *transaction,
	device_claim_proposal_object_t *proposal,
	device_claim_receipt_object_t *receipt, const void *proposal_records,
	uint32_t proposal_record_bytes, cap_handle_t *out_proposal_handle,
	cap_handle_t *out_receipt_handle,
	cap_handle_t out_future_handles[CAP_PUBLICATION_MAX_RESERVATIONS]);
bool device_claim_transaction_abort(device_claim_transaction_t *transaction,
	int error, uint64_t timestamp_ns);
void device_claim_transaction_get(device_claim_transaction_t *transaction);
void device_claim_transaction_put(device_claim_transaction_t *transaction);
void device_claim_proposal_object_put(device_claim_proposal_object_t *proposal);
void device_claim_receipt_object_put(device_claim_receipt_object_t *receipt);
int device_claim_proposal_describe(device_claim_proposal_object_t *proposal,
	uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags);
int device_claim_receipt_open(device_discovery_catalog_object_t *catalog,
	const zero_experimental_device_identity_t *request_identity,
	device_claim_receipt_object_t **out_receipt);
int device_claim_receipt_read(device_claim_receipt_object_t *receipt,
	zero_experimental_device_receipt_status_record_t *out_status);
int device_claim_receipt_forget(device_claim_receipt_object_t *receipt);
void device_claim_catalog_kill(device_discovery_catalog_object_t *catalog);
irq_flags_t device_claim_lock_acquire(void);
void device_claim_lock_release(irq_flags_t flags);
void device_claim_transaction_publish_committed(
	device_claim_transaction_t *transaction, uint64_t timestamp_ns);
void device_claim_transaction_publish_revoking(
	device_claim_transaction_t *transaction);
void device_claim_transaction_publish_terminal(
	device_claim_transaction_t *transaction, device_claim_state_t terminal,
	uint32_t revoke_reason, uint32_t cleanup_errno, uint64_t timestamp_ns);
void device_claim_transaction_publish_aborted(
	device_claim_transaction_t *transaction, uint32_t error,
	uint64_t timestamp_ns);
void device_claim_transaction_flush_state(
	device_claim_transaction_t *transaction);
int device_claim_capability_propose(process_t *manager,
	cap_handle_t catalog_handle, cap_handle_t view_handle,
	cap_handle_t target_process_handle, const void *profile_records,
	uint32_t profile_bytes, uint64_t expiry_ns,
	cap_handle_t *out_proposal_handle);
int64_t device_claim_propose_syscall(process_t *manager,
	cap_handle_t catalog_handle, cap_handle_t view_handle,
	cap_handle_t target_process_handle, uintptr_t user_profile,
	uint64_t profile_bytes, uint64_t expiry_ns);
int64_t device_claim_proposal_describe_syscall(process_t *manager,
	cap_handle_t proposal_handle, uint64_t cursor, uintptr_t user_buffer,
	uint64_t capacity, uint64_t flags);
int64_t device_claim_receipt_open_syscall(process_t *manager,
	cap_handle_t catalog_handle, uint64_t request_low, uint64_t request_high);
int64_t device_claim_receipt_state_read_syscall(process_t *manager,
	cap_handle_t receipt_handle, uintptr_t user_buffer,
	uint64_t capacity, uint64_t flags);
int64_t device_claim_state_wait_syscall(process_t *process,
	cap_handle_t handle, uint64_t observed_sequence, uint64_t deadline_ns,
	cap_handle_t wait_token, uint64_t flags);
int64_t device_claim_receipt_forget_syscall(process_t *manager,
	cap_handle_t receipt_handle);
int64_t device_claim_commit_syscall(process_t *manager,
	cap_handle_t proposal_handle);
int device_claim_commit_at(process_t *manager, cap_handle_t proposal_handle,
	uint64_t now);
int64_t device_claim_mmio_map(process_t *process, cap_handle_t resource_handle,
	const zero_experimental_device_mmio_map_request_t *request);
int64_t device_claim_mmio_map_syscall(process_t *process,
	cap_handle_t resource_handle, uintptr_t user_request);
int64_t device_claim_mmio_unmap_syscall(process_t *process,
	cap_handle_t mapping_handle);
int64_t device_claim_control_state_read_syscall(process_t *process,
	cap_handle_t control_handle, uintptr_t user_buffer,
	uint64_t capacity, uint64_t flags);
int64_t device_claim_control_revoke_syscall(process_t *process,
	cap_handle_t control_handle, uint64_t reason, uint64_t flags);
int64_t device_claim_bundle_describe_syscall(process_t *process,
	cap_handle_t bundle_handle, uint64_t cursor, uintptr_t user_buffer,
	uint64_t capacity, uint64_t flags);
int64_t device_claim_pio_read_syscall(process_t *process, cap_handle_t handle,
	uint64_t offset, uint32_t width);
int64_t device_claim_pio_write_syscall(process_t *process, cap_handle_t handle,
	uint64_t offset, uint32_t width, uint32_t value);
int64_t device_claim_irq_arm_syscall(process_t *process, cap_handle_t handle);
int64_t device_claim_irq_mask_syscall(process_t *process, cap_handle_t handle);
int64_t device_claim_irq_delivery_read_syscall(process_t *process,
	cap_handle_t handle, uintptr_t user_buffer, uint64_t capacity,
	uint64_t flags);
int64_t device_claim_irq_ack_syscall(process_t *process, cap_handle_t handle,
	uint64_t identity_low, uint64_t identity_high, uint64_t flags);
int64_t device_claim_irq_wait_syscall(process_t *process, cap_handle_t handle,
	uintptr_t user_request);
