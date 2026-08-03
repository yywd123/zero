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

void device_claim_spawn_init(device_claim_spawn_state_t *state) {
	if(state) memset(state, 0, sizeof(*state));
}

int device_claim_spawn_prepare(device_claim_spawn_state_t *state,
		const device_claim_spawn_ops_t *ops, void *ops_context, uint64_t process,
		uint64_t process_identity, device_claim_spawn_outputs_t *out_outputs) {
	if(!state || !valid_ops(ops) || !process || !process_identity || !out_outputs
			|| state->status_memory || state->proposal || state->receipt
			|| state->control || state->status_mapped || state->claim_committed
			|| state->ownership_transferred) return -1;
	memset(out_outputs, 0, sizeof(*out_outputs));
	state->owner_process_identity = process_identity;
	int error = ops->status_create(ops_context, &state->status_memory);
	if(error != 0 || state->status_memory == 0) return error != 0 ? error : -1;
	error = ops->status_map(ops_context, state->status_memory);
	if(error != 0) return error;
	state->status_mapped = true;
	error = ops->status_map_child(ops_context, state->status_memory, process);
	if(error != 0) return error;
	error = ops->claim_propose(ops_context, process, process_identity,
		&state->proposal);
	if(error != 0 || state->proposal == 0) return error != 0 ? error : -1;
	error = ops->proposal_parse(ops_context, state->proposal, &state->receipt,
		&state->control, out_outputs);
	if(error != 0 || state->receipt == 0 || state->control == 0
			|| out_outputs->bundle == 0 || out_outputs->pio == 0
			|| out_outputs->irq == 0) return error != 0 ? error : -1;
	error = ops->claim_commit(ops_context, state->proposal);
	if(error != 0) return error;
	state->proposal = 0;
	state->claim_committed = true;
	error = ops->receipt_wait(ops_context, state->receipt,
		ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED);
	return error;
}

int device_claim_spawn_abort(device_claim_spawn_state_t *state,
		const device_claim_spawn_ops_t *ops, void *ops_context) {
	if(!state || !valid_ops(ops)) return -1;
	if(state->ownership_transferred) return 0;
	int first_error = 0;
	if(state->proposal != 0) {
		int error = ops->proposal_close(ops_context, state->proposal);
		if(error == 0) {
			state->proposal = 0;
			state->control = 0;
			state->abort_wait_pending = state->receipt != 0;
		} else first_error = error;
	}
	if(state->abort_wait_pending) {
		int error = ops->receipt_wait(ops_context, state->receipt,
			ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED);
		if(error == 0) state->abort_wait_pending = false;
		else if(first_error == 0) first_error = error;
	}
	if(state->claim_committed && state->control != 0) {
		if(!state->revoke_requested) {
			int error = ops->control_revoke(ops_context, state->control);
			if(error == 0) state->revoke_requested = true;
			else if(first_error == 0) first_error = error;
		}
		if(state->revoke_requested) {
			int error = ops->receipt_wait(ops_context, state->receipt,
				ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
			if(error == 0) state->claim_committed = false;
			else if(first_error == 0) first_error = error;
		}
	}
	if(state->proposal == 0 && !state->claim_committed
			&& !state->abort_wait_pending
			&& state->receipt != 0) {
		int error = 0;
		if(!state->receipt_forgotten) {
			error = ops->receipt_forget(ops_context, state->receipt);
			if(error == 0) state->receipt_forgotten = true;
		}
		if(error == 0) {
			error = ops->handle_close(ops_context, state->receipt);
			if(error == 0) {
				state->receipt = 0;
				state->receipt_forgotten = false;
			}
		}
		if(error != 0 && first_error == 0) first_error = error;
	}
	if(state->proposal == 0 && !state->claim_committed
			&& !state->abort_wait_pending
			&& state->control != 0) {
		int error = ops->handle_close(ops_context, state->control);
		if(error == 0) state->control = 0;
		else if(first_error == 0) first_error = error;
	}
	if(state->status_mapped) {
		int error = ops->status_unmap(ops_context, state->status_memory);
		if(error == 0) state->status_mapped = false;
		else if(first_error == 0) first_error = error;
	}
	if(!state->status_mapped && state->status_memory != 0) {
		int error = ops->handle_close(ops_context, state->status_memory);
		if(error == 0) state->status_memory = 0;
		else if(first_error == 0) first_error = error;
	}
	if(state->status_memory == 0 && state->proposal == 0 && state->receipt == 0
			&& state->control == 0) state->owner_process_identity = 0;
	return first_error;
}

int device_claim_spawn_commit(device_claim_spawn_state_t *state) {
	if(!state || !state->claim_committed || state->proposal != 0
			|| state->receipt == 0 || state->control == 0
			|| state->status_memory == 0 || !state->status_mapped
			|| state->abort_wait_pending) return -1;
	state->ownership_transferred = true;
	return 0;
}

int device_claim_spawn_owner_dead_cleanup(device_claim_spawn_state_t *state,
		const device_claim_spawn_ops_t *ops, void *ops_context,
		uint64_t owner_process_identity) {
	if(!state || !valid_ops(ops) || !state->ownership_transferred
			|| owner_process_identity == 0
			|| state->owner_process_identity != owner_process_identity) return -1;
	int first_error = 0;
	if(state->claim_committed) {
		int error = ops->receipt_wait(ops_context, state->receipt,
			ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED);
		if(error == 0) state->claim_committed = false;
		else return error;
	}
	if(!state->claim_committed && state->receipt != 0) {
		int error = 0;
		if(!state->receipt_forgotten) {
			error = ops->receipt_forget(ops_context, state->receipt);
			if(error == 0) state->receipt_forgotten = true;
		}
		if(error == 0) {
			error = ops->handle_close(ops_context, state->receipt);
			if(error == 0) {
				state->receipt = 0;
				state->receipt_forgotten = false;
			}
		}
		if(error != 0 && first_error == 0) first_error = error;
	}
	if(!state->claim_committed && state->control != 0) {
		int error = ops->handle_close(ops_context, state->control);
		if(error == 0) state->control = 0;
		else if(first_error == 0) first_error = error;
	}
	if(state->status_mapped) {
		int error = ops->status_unmap(ops_context, state->status_memory);
		if(error == 0) state->status_mapped = false;
		else if(first_error == 0) first_error = error;
	}
	if(!state->status_mapped && state->status_memory != 0) {
		int error = ops->handle_close(ops_context, state->status_memory);
		if(error == 0) state->status_memory = 0;
		else if(first_error == 0) first_error = error;
	}
	if(!state->claim_committed && state->receipt == 0 && state->control == 0
			&& state->status_memory == 0 && !state->status_mapped) {
		state->ownership_transferred = false;
		state->revoke_requested = false;
		state->owner_process_identity = 0;
	}
	return first_error;
}
