#include <service/experimental/device_claim_spawn.h>
#include <zero/experimental/device.h>

#include "test.h"

typedef enum claim_fail_stage {
	CLAIM_FAIL_NONE,
	CLAIM_FAIL_STATUS_CREATE,
	CLAIM_FAIL_STATUS_MAP,
	CLAIM_FAIL_STATUS_MAP_CHILD,
	CLAIM_FAIL_PROPOSE,
	CLAIM_FAIL_PARSE,
	CLAIM_FAIL_COMMIT,
	CLAIM_FAIL_COMMITTED_WAIT,
} claim_fail_stage_t;

typedef struct claim_fake {
	claim_fail_stage_t fail_stage;
	bool status_live;
	bool status_mapped;
	bool proposal_live;
	bool receipt_live;
	bool control_live;
	bool claim_active;
	uint32_t proposal_close_calls;
	uint32_t revoke_calls;
	uint32_t receipt_wait_calls;
	uint32_t commit_calls;
	uint32_t committed_wait_pending_count;
	uint32_t forget_calls;
	uint32_t fail_abort_wait_count;
	uint32_t fail_terminal_wait_count;
	uint32_t fail_proposal_close_count;
	uint32_t fail_receipt_close_count;
	bool mmio_outputs;
} claim_fake_t;

static int fake_status_create(void *opaque, uint64_t *out_memory) {
	claim_fake_t *fake = opaque;
	if(fake->fail_stage == CLAIM_FAIL_STATUS_CREATE) return -10;
	fake->status_live = true;
	*out_memory = 11;
	return 0;
}

static int fake_status_map(void *opaque, uint64_t memory) {
	claim_fake_t *fake = opaque;
	if(memory != 11 || !fake->status_live) return -11;
	if(fake->fail_stage == CLAIM_FAIL_STATUS_MAP) return -12;
	fake->status_mapped = true;
	return 0;
}

static int fake_status_map_child(void *opaque, uint64_t memory,
		uint64_t process) {
	claim_fake_t *fake = opaque;
	if(memory != 11 || process != 21 || !fake->status_mapped) return -13;
	return fake->fail_stage == CLAIM_FAIL_STATUS_MAP_CHILD ? -14 : 0;
}

static int fake_claim_propose(void *opaque, uint64_t process,
		uint64_t process_identity, uint64_t *out_proposal) {
	claim_fake_t *fake = opaque;
	if(process != 21 || process_identity != 22) return -15;
	if(fake->fail_stage == CLAIM_FAIL_PROPOSE) return -16;
	fake->proposal_live = true;
	fake->receipt_live = true;
	*out_proposal = 12;
	return 0;
}

static int fake_proposal_parse(void *opaque, uint64_t proposal,
		uint64_t *out_receipt, uint64_t *out_control,
		device_claim_spawn_outputs_t *out_outputs) {
	claim_fake_t *fake = opaque;
	if(proposal != 12 || !fake->proposal_live) return -17;
	*out_receipt = 13;
	*out_control = 14;
	*out_outputs = fake->mmio_outputs
		? (device_claim_spawn_outputs_t) { .bundle = 15, .mmio = 18 }
		: (device_claim_spawn_outputs_t) {
			.bundle = 15,
			.pio = 16,
			.irq = 17,
		};
	return fake->fail_stage == CLAIM_FAIL_PARSE ? -18 : 0;
}

static int fake_claim_commit(void *opaque, uint64_t proposal) {
	claim_fake_t *fake = opaque;
	fake->commit_calls++;
	if(proposal != 12 || !fake->proposal_live) return -19;
	if(fake->fail_stage == CLAIM_FAIL_COMMIT) return -20;
	fake->proposal_live = false;
	fake->control_live = true;
	fake->claim_active = true;
	return 0;
}

static int fake_receipt_wait(void *opaque, uint64_t receipt, uint32_t state) {
	claim_fake_t *fake = opaque;
	if(receipt != 13 || !fake->receipt_live) return -21;
	fake->receipt_wait_calls++;
	if(state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED) {
		if(fake->committed_wait_pending_count != 0) {
			fake->committed_wait_pending_count--;
			return DEVICE_CLAIM_SPAWN_PENDING;
		}
		return fake->fail_stage == CLAIM_FAIL_COMMITTED_WAIT ? -22 : 0;
	}
	if(state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED) {
		if(fake->fail_abort_wait_count != 0) {
			fake->fail_abort_wait_count--;
			return -23;
		}
		return fake->proposal_live ? -24 : 0;
	}
	if(state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED) {
		if(fake->fail_terminal_wait_count != 0) {
			fake->fail_terminal_wait_count--;
			return -25;
		}
		if(fake->claim_active) return -26;
		return 0;
	}
	return -27;
}

static int fake_proposal_close(void *opaque, uint64_t proposal) {
	claim_fake_t *fake = opaque;
	if(proposal != 12 || !fake->proposal_live) return -28;
	fake->proposal_close_calls++;
	if(fake->fail_proposal_close_count != 0) {
		fake->fail_proposal_close_count--;
		return -33;
	}
	fake->proposal_live = false;
	return 0;
}

static int fake_control_revoke(void *opaque, uint64_t control) {
	claim_fake_t *fake = opaque;
	if(control != 14 || !fake->control_live || !fake->claim_active) return -29;
	fake->revoke_calls++;
	fake->claim_active = false;
	return 0;
}

static int fake_receipt_forget(void *opaque, uint64_t receipt) {
	claim_fake_t *fake = opaque;
	if(receipt != 13 || !fake->receipt_live || fake->proposal_live
			|| fake->claim_active) return -30;
	fake->forget_calls++;
	return 0;
}

static int fake_handle_close(void *opaque, uint64_t handle) {
	claim_fake_t *fake = opaque;
	if(handle == 11 && fake->status_live && !fake->status_mapped) {
		fake->status_live = false;
		return 0;
	}
	if(handle == 13 && fake->receipt_live && !fake->proposal_live
			&& !fake->claim_active) {
		if(fake->fail_receipt_close_count != 0) {
			fake->fail_receipt_close_count--;
			return -34;
		}
		fake->receipt_live = false;
		return 0;
	}
	if(handle == 14 && fake->control_live && !fake->claim_active) {
		fake->control_live = false;
		return 0;
	}
	return -31;
}

static int fake_status_unmap(void *opaque, uint64_t memory) {
	claim_fake_t *fake = opaque;
	if(memory != 11 || !fake->status_mapped) return -32;
	fake->status_mapped = false;
	return 0;
}

static const device_claim_spawn_ops_t fake_ops = {
	.status_create = fake_status_create,
	.status_map = fake_status_map,
	.status_map_child = fake_status_map_child,
	.claim_propose = fake_claim_propose,
	.proposal_parse = fake_proposal_parse,
	.claim_commit = fake_claim_commit,
	.receipt_wait = fake_receipt_wait,
	.proposal_close = fake_proposal_close,
	.control_revoke = fake_control_revoke,
	.receipt_forget = fake_receipt_forget,
	.handle_close = fake_handle_close,
	.status_unmap = fake_status_unmap,
};

static bool no_live_resources(const claim_fake_t *fake,
		const device_claim_spawn_state_t *state) {
	return !fake->status_live && !fake->status_mapped && !fake->proposal_live
		&& !fake->receipt_live && !fake->control_live && !fake->claim_active
		&& state->status_memory == 0 && state->proposal == 0
		&& state->receipt == 0 && state->control == 0
		&& !state->status_mapped && !state->abort_wait_pending
		&& !state->claim_committed && !state->receipt_forgotten;
}

static bool prepare_failure_matrix_test(void) {
	const claim_fail_stage_t stages[] = {
		CLAIM_FAIL_STATUS_CREATE,
		CLAIM_FAIL_STATUS_MAP,
		CLAIM_FAIL_STATUS_MAP_CHILD,
		CLAIM_FAIL_PROPOSE,
		CLAIM_FAIL_PARSE,
		CLAIM_FAIL_COMMIT,
		CLAIM_FAIL_COMMITTED_WAIT,
	};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(stages); i++) {
		claim_fake_t fake = { .fail_stage = stages[i] };
		device_claim_spawn_state_t state;
		device_claim_spawn_init(&state);
		device_claim_spawn_outputs_t outputs;
		TEST_CHECK(device_claim_spawn_prepare(&state, &fake_ops, &fake, 21, 22,
			&outputs) != 0);
		TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == 0
			&& no_live_resources(&fake, &state));
		if(stages[i] == CLAIM_FAIL_COMMITTED_WAIT)
			TEST_CHECK(fake.revoke_calls == 1 && fake.proposal_close_calls == 0);
		else if(stages[i] >= CLAIM_FAIL_PARSE)
			TEST_CHECK(fake.proposal_close_calls == 1 && fake.revoke_calls == 0);
	}
	return true;
}

static bool abort_retry_test(void) {
	claim_fake_t fake = {
		.fail_stage = CLAIM_FAIL_COMMIT,
		.fail_proposal_close_count = 1,
	};
	device_claim_spawn_state_t state;
	device_claim_spawn_init(&state);
	device_claim_spawn_outputs_t outputs;
	TEST_CHECK(device_claim_spawn_prepare(&state, &fake_ops, &fake, 21, 22,
		&outputs) == -20);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == -33
		&& state.proposal == 12 && fake.proposal_live
		&& fake.forget_calls == 0);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == 0
		&& fake.proposal_close_calls == 2 && fake.forget_calls == 1
		&& no_live_resources(&fake, &state));

	fake = (claim_fake_t) {
		.fail_stage = CLAIM_FAIL_COMMIT,
		.fail_abort_wait_count = 1,
	};
	device_claim_spawn_init(&state);
	TEST_CHECK(device_claim_spawn_prepare(&state, &fake_ops, &fake, 21, 22,
		&outputs) == -20);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == -23
		&& state.abort_wait_pending && state.receipt == 13
		&& fake.proposal_close_calls == 1 && fake.forget_calls == 0);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == 0
		&& fake.proposal_close_calls == 1 && fake.forget_calls == 1
		&& no_live_resources(&fake, &state));

	fake = (claim_fake_t) {
		.fail_stage = CLAIM_FAIL_COMMITTED_WAIT,
		.fail_terminal_wait_count = 1,
	};
	device_claim_spawn_init(&state);
	TEST_CHECK(device_claim_spawn_prepare(&state, &fake_ops, &fake, 21, 22,
		&outputs) == -22);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == -25
		&& state.revoke_requested && state.claim_committed
		&& fake.revoke_calls == 1);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == 0
		&& fake.revoke_calls == 1 && no_live_resources(&fake, &state));
	return true;
}

static bool ownership_transfer_test(void) {
	claim_fake_t fake = {0};
	device_claim_spawn_state_t state;
	device_claim_spawn_init(&state);
	device_claim_spawn_outputs_t outputs;
	TEST_CHECK(device_claim_spawn_prepare(&state, &fake_ops, &fake, 21, 22,
		&outputs) == 0 && outputs.bundle == 15 && outputs.pio == 16
		&& outputs.irq == 17);
	TEST_CHECK(device_claim_spawn_commit(&state) == 0
		&& state.ownership_transferred);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == 0
		&& fake.claim_active && fake.status_live && fake.status_mapped
		&& fake.receipt_live && fake.control_live && fake.revoke_calls == 0);
	return true;
}

static bool owner_death_cleanup_test(void) {
	claim_fake_t fake = {0};
	device_claim_spawn_state_t state;
	device_claim_spawn_init(&state);
	device_claim_spawn_outputs_t outputs;
	TEST_CHECK(device_claim_spawn_prepare(&state, &fake_ops, &fake, 21, 22,
		&outputs) == 0 && device_claim_spawn_commit(&state) == 0);
	fake.claim_active = false;
	fake.fail_terminal_wait_count = 1;
	TEST_CHECK(device_claim_spawn_owner_dead_cleanup(&state, &fake_ops, &fake, 23)
		== -1 && state.ownership_transferred && state.claim_committed);
	TEST_CHECK(device_claim_spawn_owner_dead_cleanup(&state, &fake_ops, &fake, 22)
		== -25 && state.ownership_transferred && state.claim_committed
		&& fake.revoke_calls == 0 && fake.forget_calls == 0
		&& fake.status_mapped && fake.status_live);
	fake.fail_receipt_close_count = 1;
	TEST_CHECK(device_claim_spawn_owner_dead_cleanup(&state, &fake_ops, &fake, 22)
		== -34 && state.receipt_forgotten && fake.forget_calls == 1
		&& fake.revoke_calls == 0);
	TEST_CHECK(device_claim_spawn_owner_dead_cleanup(&state, &fake_ops, &fake, 22)
		== 0 && !state.ownership_transferred && fake.revoke_calls == 0
		&& fake.forget_calls == 1 && no_live_resources(&fake, &state));
	return true;
}

static bool reentrant_prepare_test(void) {
	claim_fake_t fake = { .committed_wait_pending_count = 2 };
	device_claim_spawn_state_t state;
	device_claim_spawn_init(&state);
	device_claim_spawn_outputs_t outputs = {0};
	int result;
	uint32_t steps = 0;
	do {
		result = device_claim_spawn_prepare_step(&state, &fake_ops, &fake,
			21, 22, &outputs);
		steps++;
		TEST_CHECK(steps < 16);
	} while(result == DEVICE_CLAIM_SPAWN_PENDING);
	TEST_CHECK(result == DEVICE_CLAIM_SPAWN_COMPLETE && steps == 9
		&& fake.commit_calls == 1 && fake.receipt_wait_calls == 3
		&& outputs.bundle == 15 && outputs.pio == 16 && outputs.irq == 17
		&& state.stage == DEVICE_CLAIM_SPAWN_PREPARED);
	TEST_CHECK(device_claim_spawn_prepare_step(&state, &fake_ops, &fake,
		21, 23, &outputs) == -1);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == 0
		&& fake.revoke_calls == 1 && no_live_resources(&fake, &state));
	return true;
}

static bool mmio_prepare_test(void) {
	claim_fake_t fake = { .mmio_outputs = true };
	device_claim_spawn_state_t state;
	device_claim_spawn_init(&state);
	device_claim_spawn_outputs_t outputs;
	TEST_CHECK(device_claim_spawn_prepare(&state, &fake_ops, &fake, 21, 22,
		&outputs) == 0 && outputs.bundle == 15 && outputs.mmio == 18
		&& outputs.pio == 0 && outputs.irq == 0);
	TEST_CHECK(device_claim_spawn_abort(&state, &fake_ops, &fake) == 0
		&& fake.revoke_calls == 1 && no_live_resources(&fake, &state));
	return true;
}

bool device_claim_spawn_test(void) {
	return prepare_failure_matrix_test() && abort_retry_test()
		&& ownership_transfer_test() && owner_death_cleanup_test()
		&& reentrant_prepare_test() && mmio_prepare_test();
}
