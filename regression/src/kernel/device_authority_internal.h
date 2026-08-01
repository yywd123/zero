#pragma once

#include <kernel/synthetic_device.h>

#include <kernel/lifetime_anchor.h>
#include <kernel/physical_resource_registry.h>
#include <kernel/process.h>

#define DEVICE_AUTHORITY_INTERNAL __attribute__((visibility("hidden")))

typedef enum device_pio_gate_state {
	DEVICE_PIO_GATE_OPEN,
	DEVICE_PIO_GATE_CLOSING,
	DEVICE_PIO_GATE_DRAINED,
} device_pio_gate_state_t;

typedef struct device_pio_operation_gate {
	uint64_t resource_identity;
	uint32_t active;
	device_pio_gate_state_t state;
} device_pio_operation_gate_t;

typedef enum device_irq_state {
	DEVICE_IRQ_DETACHED,
	DEVICE_IRQ_MASKED,
	DEVICE_IRQ_UNMASK_PREPARED,
	DEVICE_IRQ_UNMASKED,
	DEVICE_IRQ_MASK_PREPARED,
	DEVICE_IRQ_PENDING_MASKED,
	DEVICE_IRQ_REVOKING,
	DEVICE_IRQ_FAULTED,
} device_irq_state_t;

typedef enum device_irq_cleanup_debt {
	DEVICE_IRQ_DEBT_NONE,
	DEVICE_IRQ_DEBT_MASK,
	DEVICE_IRQ_DEBT_UNREGISTER,
	DEVICE_IRQ_DEBT_VECTOR,
} device_irq_cleanup_debt_t;

struct device_authority_claim {
	kobject_t object;
	process_t *owner;
	lifetime_subscription_t owner_subscription;
	capability_dependency_t manager_dependency;
	uint64_t identity;
	uint64_t owner_identity;
	uint64_t generation;
	device_v1_identity_t device_identity;
	physical_resource_claim_t physical_claim;
	physical_resource_lease_t physical_lease;
	list_node_t mappings;
	list_node_t reap_node;
	bool revoking;
	bool revoke_prepared;
	bool cleanup_running;
	uint32_t cleanup_complete;
	bool reap_queued;
	bool active_reference_held;
	bool registry_revoke;
	bool irq_installing;
	struct device_resource *irq_resource;
	uint32_t mmio_operations;
	device_pio_operation_gate_t pio_gates[DEVICE_V1_MAX_RESOURCES];
	uint16_t pio_gate_count;
	uint8_t pool_slot;
};

struct device_resource {
	kobject_t object;
	synthetic_device_claim_t *claim;
	device_v1_resource_authority_t authority;
	physical_resource_claim_t physical_claim;
	list_node_t irq_waiters;
	uint64_t irq_sequence;
	uint64_t irq_acknowledged_sequence;
	uint32_t irq_waiter_count;
	uintptr_t irq_ctrl_data;
	uint32_t irq_gsi;
	uint8_t irq_vector;
	device_irq_state_t irq_state;
	device_irq_cleanup_debt_t irq_cleanup_debt;
	bool irq_vector_allocated;
	uint8_t pool_slot;
};

typedef struct synthetic_device_wake_batch {
	synthetic_device_waiter_t *waiters[SYNTHETIC_DEVICE_MAX_WAITERS];
	uint32_t count;
} synthetic_device_wake_batch_t;

DEVICE_AUTHORITY_INTERNAL irq_flags_t synthetic_lock(void);
DEVICE_AUTHORITY_INTERNAL void synthetic_unlock(irq_flags_t flags);
DEVICE_AUTHORITY_INTERNAL int device_authority_resource_lookup(
	process_t *process, cap_handle_t handle,
	uint64_t rights, synthetic_device_resource_t **out_resource);
DEVICE_AUTHORITY_INTERNAL int device_authority_irq_resource_lookup(
	process_t *process,
	cap_handle_t handle, uint64_t rights,
	synthetic_device_resource_t **out_resource);
DEVICE_AUTHORITY_INTERNAL int device_authority_resource_validate(
	synthetic_device_resource_t *resource,
	process_t *caller);
DEVICE_AUTHORITY_INTERNAL bool device_authority_resource_active_locked(
	synthetic_device_resource_t *resource);
DEVICE_AUTHORITY_INTERNAL void device_authority_collect_resource_waiters_locked(
	synthetic_device_resource_t *resource,
	synthetic_device_wake_batch_t *batch);
DEVICE_AUTHORITY_INTERNAL void device_authority_wake_waiters(
	synthetic_device_wake_batch_t *batch,
	wait_result_t result);
DEVICE_AUTHORITY_INTERNAL device_pio_operation_gate_t *
device_authority_pio_gate_locked(
	synthetic_device_claim_t *claim, uint64_t resource_identity);
DEVICE_AUTHORITY_INTERNAL bool device_authority_claim_queue_cleanup(
	synthetic_device_claim_t *claim);
DEVICE_AUTHORITY_INTERNAL int device_authority_mmio_revoke_mappings(
	synthetic_device_claim_t *claim);

DEVICE_AUTHORITY_INTERNAL struct intr_regs_frame *synthetic_irq_dispatch(
	struct intr_regs_frame *frame,
	void *data);
DEVICE_AUTHORITY_INTERNAL int synthetic_revoke_irq(
	synthetic_device_claim_t *claim);
DEVICE_AUTHORITY_INTERNAL int device_irq_probe(
	synthetic_device_resource_t *resource, process_t *process,
	uint64_t *out_sequence);
