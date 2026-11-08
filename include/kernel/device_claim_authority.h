#pragma once

#include <kernel/device_claim.h>
#include <kernel/physical_resource_registry.h>
#include <kernel/lifetime_anchor.h>

typedef enum {
	DEVICE_CLAIM_AUTHORITY_STAGED,
	DEVICE_CLAIM_AUTHORITY_ACTIVE,
	DEVICE_CLAIM_AUTHORITY_REVOKING,
	DEVICE_CLAIM_AUTHORITY_RELEASED,
} device_claim_authority_state_t;

typedef struct device_claim_mmio_lease {
	physical_resource_lease_t lease;
	physical_resource_claim_t claim;
	struct device_claim_authority *owner;
} device_claim_mmio_lease_t;

typedef struct device_claim_authority {
	kobject_t object;
	volatile uint32_t state;
	device_claim_transaction_t *transaction;
	zero_experimental_device_identity_t claim_identity;
	zero_experimental_device_identity_t device_identity;
	device_discovery_locator_t device_locator;
	zero_experimental_device_identity_t class_identity;
	uint64_t device_generation;
	uint64_t device_incarnation;
	uint64_t topology_generation;
	device_discovery_private_binding_t private_binding;
	uint64_t owner_identity;
	/*
	 * 一个 device claim 可以覆盖多个 MMIO aperture（例如 VGA 的 LFB 与
	 * register BAR）。每个 aperture 有独立 physical lease；map 只允许
	 * 已租约的 aperture。primary_mmio 的“唯一可 map aperture”语义已由
	 * 每资源 lease_slot 取代。
	 */
	device_claim_mmio_lease_t mmio_leases[DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	uint16_t mmio_lease_count;
	lifetime_subscription_t owner_subscription;
	raw_spinlock_t operation_lock;
	list_node_t mappings;
	uint32_t active_operations;
	uint32_t mapping_count;
	uint32_t pending_revoke_reason;
	bool cleanup_running;
	list_node_t reap_node;
	bool reap_queued;
	bool catalog_registered;
	volatile uint32_t publication_gate;
	struct device_claim_irq_resource_object *irq_resource;
	const struct device_claim_profile_backend *backend;
	bool published;
	uint8_t pool_slot;
} device_claim_authority_t;

typedef struct device_claim_control_object {
	kobject_t object;
	device_claim_authority_t *claim;
	struct wait_operation *state_wait_operation;
	uint8_t pool_slot;
} device_claim_control_object_t;

typedef struct device_claim_bundle_object {
	kobject_t object;
	device_claim_authority_t *claim;
	uint8_t pool_slot;
} device_claim_bundle_object_t;

typedef struct device_claim_mmio_resource_object {
	kobject_t object;
	device_claim_authority_t *claim;
	zero_experimental_device_proposal_resource_record_t resource;
	zero_experimental_device_mmio_detail_record_t detail;
	/* 指向 claim->mmio_leases 的槽位；-1 表示尚未建立租约。 */
	int16_t lease_slot;
	uint8_t pool_slot;
} device_claim_mmio_resource_object_t;

typedef struct device_claim_pio_resource_object {
	kobject_t object;
	device_claim_authority_t *claim;
	zero_experimental_device_proposal_resource_record_t resource;
	zero_experimental_device_pio_detail_record_t detail;
	uint8_t pool_slot;
} device_claim_pio_resource_object_t;

typedef struct device_claim_irq_resource_object {
	kobject_t object;
	device_claim_authority_t *claim;
	zero_experimental_device_proposal_resource_record_t resource;
	zero_experimental_device_irq_detail_record_t detail;
	uintptr_t ctrl_data;
	uint32_t gsi;
	uint8_t vector;
	bool vector_allocated;
	bool registered;
	irq_spinlock_t lock;
	uint32_t state;
	uint64_t delivery_sequence;
	zero_experimental_device_identity_t delivery_identity;
	uint64_t delivery_timestamp_ns;
	bool outstanding;
	struct wait_operation *wait_operation;
	uint8_t pool_slot;
} device_claim_irq_resource_object_t;

typedef struct device_claim_staged_resources {
	device_claim_control_object_t *control;
	device_claim_bundle_object_t *bundle;
	kobject_t *objects[DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	/* mmio 是第一个 MMIO aperture，保留给只需要单 aperture 的调用者。 */
	device_claim_mmio_resource_object_t *mmio;
	device_claim_mmio_resource_object_t *mmios[DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	uint16_t mmio_count;
	/* pio 是第一个 PIO 范围，保留给只需要单范围的调用者。 */
	device_claim_pio_resource_object_t *pio;
	device_claim_pio_resource_object_t *pios[DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	uint16_t pio_count;
	device_claim_irq_resource_object_t *irq;
} device_claim_staged_resources_t;

int device_claim_authority_stage(device_claim_transaction_t *transaction,
	process_t *target, const struct device_claim_profile_backend *backend,
	const zero_experimental_device_identity_t *claim_identity,
	device_claim_staged_resources_t *out_resources);
int device_claim_authority_prepare_mmio(device_claim_authority_t *claim,
	device_claim_mmio_resource_object_t *mmio);
bool device_claim_authority_mmio_leases_pinned(device_claim_authority_t *claim);
void device_claim_authority_mmio_lease_unpin(device_claim_authority_t *claim);
int device_claim_authority_prepare_isa_irq(device_claim_authority_t *claim,
	device_claim_irq_resource_object_t *irq, uint8_t isa_irq);
int device_claim_authority_catalog_reserve(device_claim_authority_t *claim);
bool device_claim_authority_publish(device_claim_authority_t *claim,
	uint64_t committed_timestamp_ns);
void device_claim_authority_abort(device_claim_authority_t *claim);
int device_claim_authority_revoke(device_claim_authority_t *claim,
	uint32_t reason);
void device_claim_authority_reap(size_t budget);
void device_claim_authority_fault(device_claim_authority_t *claim,
	uint32_t reason);
void device_claim_authority_catalog_kill(
	device_discovery_catalog_object_t *catalog);
void device_claim_control_object_put(device_claim_control_object_t *control);
void device_claim_bundle_object_put(device_claim_bundle_object_t *bundle);
void device_claim_mmio_resource_object_put(
	device_claim_mmio_resource_object_t *resource);
void device_claim_pio_resource_object_put(device_claim_pio_resource_object_t *resource);
void device_claim_irq_resource_object_put(device_claim_irq_resource_object_t *resource);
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
void device_claim_irq_wake_waiter(device_claim_irq_resource_object_t *resource,
	wait_result_t result);
#ifdef ZERO_HOST_TEST
int device_claim_irq_test_attach_wait_operation(
	device_claim_irq_resource_object_t *resource, resource_account_t *account,
	struct wait_operation **out_operation);
#endif
int device_claim_control_read(device_claim_control_object_t *control,
	zero_experimental_device_receipt_status_record_t *out_status);
int device_claim_control_revoke(device_claim_control_object_t *control,
	uint32_t reason);
int device_claim_bundle_describe(device_claim_bundle_object_t *bundle,
	uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags);
int device_claim_mmio_revoke_mappings(device_claim_authority_t *claim);
int64_t device_claim_mmio_map_syscall(process_t *process,
	cap_handle_t resource_handle, uintptr_t user_request);
int64_t device_claim_mmio_unmap_syscall(process_t *process,
	cap_handle_t mapping_handle);
