#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct device_claim_spawn_outputs {
	uint64_t bundle;
	uint64_t pio;
	uint64_t irq;
} device_claim_spawn_outputs_t;

typedef struct device_claim_spawn_state {
	uint64_t owner_process_identity;
	uint64_t status_memory;
	uint64_t proposal;
	uint64_t receipt;
	uint64_t control;
	bool status_mapped;
	bool abort_wait_pending;
	bool claim_committed;
	bool revoke_requested;
	bool receipt_forgotten;
	bool ownership_transferred;
} device_claim_spawn_state_t;

typedef struct device_claim_spawn_ops {
	int (*status_create)(void *context, uint64_t *out_memory);
	int (*status_map)(void *context, uint64_t memory);
	int (*status_map_child)(void *context, uint64_t memory, uint64_t process);
	int (*claim_propose)(void *context, uint64_t process,
		uint64_t process_identity, uint64_t *out_proposal);
	int (*proposal_parse)(void *context, uint64_t proposal,
		uint64_t *out_receipt, uint64_t *out_control,
		device_claim_spawn_outputs_t *out_outputs);
	int (*claim_commit)(void *context, uint64_t proposal);
	int (*receipt_wait)(void *context, uint64_t receipt, uint32_t state);
	int (*proposal_close)(void *context, uint64_t proposal);
	int (*control_revoke)(void *context, uint64_t control);
	int (*receipt_forget)(void *context, uint64_t receipt);
	int (*handle_close)(void *context, uint64_t handle);
	int (*status_unmap)(void *context, uint64_t memory);
} device_claim_spawn_ops_t;

void device_claim_spawn_init(device_claim_spawn_state_t *state);
int device_claim_spawn_prepare(device_claim_spawn_state_t *state,
	const device_claim_spawn_ops_t *ops, void *ops_context, uint64_t process,
	uint64_t process_identity, device_claim_spawn_outputs_t *out_outputs);
int device_claim_spawn_abort(device_claim_spawn_state_t *state,
	const device_claim_spawn_ops_t *ops, void *ops_context);
int device_claim_spawn_commit(device_claim_spawn_state_t *state);
int device_claim_spawn_owner_dead_cleanup(device_claim_spawn_state_t *state,
	const device_claim_spawn_ops_t *ops, void *ops_context,
	uint64_t owner_process_identity);
