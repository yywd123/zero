#include <utils/memutils.h>

#include <service/experimental/device_claim_spawn.h>
#include <zero/experimental/device.h>

static bool valid_ops(const device_claim_spawn_ops_t *ops) {
	return ops && ops->status_create && ops->status_map
		&& ops->status_map_child && ops->claim_propose && ops->proposal_parse
		&& ops->claim_commit && ops->receipt_wait && ops->proposal_close
		&& ops->control_revoke && ops->receipt_forget && ops->handle_close
		&& ops->status_unmap;
}

static bool clean(const device_claim_spawn_state_t *state) {
	return state->status_memory == 0 && state->proposal == 0
		&& state->receipt == 0 && state->control == 0
		&& !state->status_mapped;
}

void device_claim_spawn_init(device_claim_spawn_state_t *state) {
	if(state) memset(state, 0, sizeof(*state));
}

int device_claim_spawn_prepare_step(device_claim_spawn_state_t *state,
		const device_claim_spawn_ops_t *ops, void *ops_context, uint64_t process,
		uint64_t process_identity, device_claim_spawn_outputs_t *out_outputs) {
	if(!state || !valid_ops(ops) || !process || !process_identity || !out_outputs
			|| state->ownership_transferred) return -1;
	if(state->stage == DEVICE_CLAIM_SPAWN_IDLE) {
		if(!clean(state) || state->claim_committed) return -1;
		state->process = process;
		state->owner_process_identity = process_identity;
		state->stage = DEVICE_CLAIM_SPAWN_STATUS_CREATE;
	} else if(state->process != process
			|| state->owner_process_identity != process_identity
			|| state->stage > DEVICE_CLAIM_SPAWN_PREPARED) return -1;

	int error;
	switch(state->stage) {
	case DEVICE_CLAIM_SPAWN_STATUS_CREATE:
		error = ops->status_create(ops_context, &state->status_memory);
		if(error != 0 || state->status_memory == 0)
			return error != 0 ? error : -1;
		state->stage = DEVICE_CLAIM_SPAWN_STATUS_MAP;
		return DEVICE_CLAIM_SPAWN_PENDING;
	case DEVICE_CLAIM_SPAWN_STATUS_MAP:
		error = ops->status_map(ops_context, state->status_memory);
		if(error != 0) return error;
		state->status_mapped = true;
		state->stage = DEVICE_CLAIM_SPAWN_STATUS_MAP_CHILD;
		return DEVICE_CLAIM_SPAWN_PENDING;
	case DEVICE_CLAIM_SPAWN_STATUS_MAP_CHILD:
		error = ops->status_map_child(ops_context, state->status_memory, process);
		if(error != 0) return error;
		state->stage = DEVICE_CLAIM_SPAWN_PROPOSE;
		return DEVICE_CLAIM_SPAWN_PENDING;
	case DEVICE_CLAIM_SPAWN_PROPOSE:
		error = ops->claim_propose(ops_context, process, process_identity,
			&state->proposal);
		if(error != 0 || state->proposal == 0)
			return error != 0 ? error : -1;
		state->stage = DEVICE_CLAIM_SPAWN_PARSE;
		return DEVICE_CLAIM_SPAWN_PENDING;
	case DEVICE_CLAIM_SPAWN_PARSE:
		error = ops->proposal_parse(ops_context, state->proposal, &state->receipt,
			&state->control, &state->outputs);
		if(error != 0 || state->receipt == 0 || state->control == 0
				|| state->outputs.bundle == 0
				|| !((state->outputs.mmio != 0 && state->outputs.pio == 0
					&& state->outputs.irq == 0)
					|| (state->outputs.mmio == 0 && state->outputs.pio != 0
						&& state->outputs.irq != 0)))
			return error != 0 ? error : -1;
		state->stage = DEVICE_CLAIM_SPAWN_COMMIT;
		return DEVICE_CLAIM_SPAWN_PENDING;
	case DEVICE_CLAIM_SPAWN_COMMIT:
		error = ops->claim_commit(ops_context, state->proposal);
		if(error != 0) return error;
		state->proposal = 0;
		state->claim_committed = true;
		state->stage = DEVICE_CLAIM_SPAWN_WAIT_COMMITTED;
		return DEVICE_CLAIM_SPAWN_PENDING;
	case DEVICE_CLAIM_SPAWN_WAIT_COMMITTED:
		error = ops->receipt_wait(ops_context, state->receipt,
			ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED);
		if(error == DEVICE_CLAIM_SPAWN_PENDING) return error;
		if(error != 0) return error;
		state->stage = DEVICE_CLAIM_SPAWN_PREPARED;
		*out_outputs = state->outputs;
		return DEVICE_CLAIM_SPAWN_COMPLETE;
	case DEVICE_CLAIM_SPAWN_PREPARED:
		*out_outputs = state->outputs;
		return DEVICE_CLAIM_SPAWN_COMPLETE;
	default:
		return -1;
	}
}

int device_claim_spawn_prepare(device_claim_spawn_state_t *state,
		const device_claim_spawn_ops_t *ops, void *ops_context, uint64_t process,
		uint64_t process_identity, device_claim_spawn_outputs_t *out_outputs) {
	int result;
	do result = device_claim_spawn_prepare_step(state, ops, ops_context,
		process, process_identity, out_outputs);
	while(result == DEVICE_CLAIM_SPAWN_PENDING);
	return result;
}

int device_claim_spawn_abort_step(device_claim_spawn_state_t *state,
		const device_claim_spawn_ops_t *ops, void *ops_context) {
	if(!state || !valid_ops(ops)) return -1;
	if(state->ownership_transferred) return DEVICE_CLAIM_SPAWN_COMPLETE;
	int error;
	if(state->proposal != 0) {
		error = ops->proposal_close(ops_context, state->proposal);
		if(error != 0) return error;
		state->proposal = 0;
		state->control = 0;
		state->abort_wait_pending = state->receipt != 0;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->abort_wait_pending) {
		error = ops->receipt_wait(ops_context, state->receipt,
			ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED);
		if(error == DEVICE_CLAIM_SPAWN_PENDING) return error;
		if(error != 0) return error;
		state->abort_wait_pending = false;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->claim_committed && state->control != 0
			&& !state->revoke_requested) {
		error = ops->control_revoke(ops_context, state->control);
		if(error != 0) return error;
		state->revoke_requested = true;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->claim_committed && state->revoke_requested) {
		error = ops->receipt_wait(ops_context, state->receipt,
			ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
		if(error == DEVICE_CLAIM_SPAWN_PENDING) return error;
		if(error != 0) return error;
		state->claim_committed = false;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(!state->claim_committed && state->receipt != 0
			&& !state->receipt_forgotten) {
		error = ops->receipt_forget(ops_context, state->receipt);
		if(error != 0) return error;
		state->receipt_forgotten = true;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(!state->claim_committed && state->receipt != 0) {
		error = ops->handle_close(ops_context, state->receipt);
		if(error != 0) return error;
		state->receipt = 0;
		state->receipt_forgotten = false;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(!state->claim_committed && state->control != 0) {
		error = ops->handle_close(ops_context, state->control);
		if(error != 0) return error;
		state->control = 0;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->status_mapped) {
		error = ops->status_unmap(ops_context, state->status_memory);
		if(error != 0) return error;
		state->status_mapped = false;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->status_memory != 0) {
		error = ops->handle_close(ops_context, state->status_memory);
		if(error != 0) return error;
		state->status_memory = 0;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	state->process = 0;
	state->owner_process_identity = 0;
	state->stage = DEVICE_CLAIM_SPAWN_IDLE;
	return DEVICE_CLAIM_SPAWN_COMPLETE;
}

int device_claim_spawn_abort(device_claim_spawn_state_t *state,
		const device_claim_spawn_ops_t *ops, void *ops_context) {
	int result;
	do result = device_claim_spawn_abort_step(state, ops, ops_context);
	while(result == DEVICE_CLAIM_SPAWN_PENDING);
	return result;
}

int device_claim_spawn_commit(device_claim_spawn_state_t *state) {
	if(!state || state->stage != DEVICE_CLAIM_SPAWN_PREPARED
			|| !state->claim_committed || state->proposal != 0
			|| state->receipt == 0 || state->control == 0
			|| state->status_memory == 0 || !state->status_mapped
			|| state->abort_wait_pending) return -1;
	state->ownership_transferred = true;
	state->stage = DEVICE_CLAIM_SPAWN_TRANSFERRED;
	return 0;
}

int device_claim_spawn_owner_dead_cleanup_step(
		device_claim_spawn_state_t *state, const device_claim_spawn_ops_t *ops,
		void *ops_context, uint64_t owner_process_identity) {
	if(!state || !valid_ops(ops) || !state->ownership_transferred
			|| owner_process_identity == 0
			|| state->owner_process_identity != owner_process_identity) return -1;
	int error;
	if(state->claim_committed) {
		error = ops->receipt_wait(ops_context, state->receipt,
			ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
		if(error == DEVICE_CLAIM_SPAWN_PENDING) return error;
		if(error != 0) return error;
		state->claim_committed = false;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->receipt != 0 && !state->receipt_forgotten) {
		error = ops->receipt_forget(ops_context, state->receipt);
		if(error != 0) return error;
		state->receipt_forgotten = true;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->receipt != 0) {
		error = ops->handle_close(ops_context, state->receipt);
		if(error != 0) return error;
		state->receipt = 0;
		state->receipt_forgotten = false;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->control != 0) {
		error = ops->handle_close(ops_context, state->control);
		if(error != 0) return error;
		state->control = 0;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->status_mapped) {
		error = ops->status_unmap(ops_context, state->status_memory);
		if(error != 0) return error;
		state->status_mapped = false;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	if(state->status_memory != 0) {
		error = ops->handle_close(ops_context, state->status_memory);
		if(error != 0) return error;
		state->status_memory = 0;
		return DEVICE_CLAIM_SPAWN_PENDING;
	}
	state->ownership_transferred = false;
	state->revoke_requested = false;
	state->owner_process_identity = 0;
	state->process = 0;
	state->stage = DEVICE_CLAIM_SPAWN_IDLE;
	return DEVICE_CLAIM_SPAWN_COMPLETE;
}

int device_claim_spawn_owner_dead_cleanup(device_claim_spawn_state_t *state,
		const device_claim_spawn_ops_t *ops, void *ops_context,
		uint64_t owner_process_identity) {
	int result;
	do result = device_claim_spawn_owner_dead_cleanup_step(state, ops,
		ops_context, owner_process_identity);
	while(result == DEVICE_CLAIM_SPAWN_PENDING);
	return result;
}
