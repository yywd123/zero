#include <string.h>

#include <service/experimental/supervisor_runtime.h>
#include <zero/abi.h>

#include "test.h"

typedef struct runtime_fake {
	uint64_t now;
	uint64_t next_handle;
	uint32_t spawn_calls;
	uint32_t wait_calls;
	uint32_t terminate_calls;
	uint32_t provider_dead_calls;
	uint32_t reconcile_calls;
	uint32_t unenroll_calls;
	uint32_t close_calls;
	uint32_t fail_spawns;
	int spawn_error_after_start;
	int terminate_error;
	bool async_spawn;
	uint32_t idle_spawn_slot;
	uint32_t idle_spawn_count;
	uint32_t spawn_calls_by_slot[SUPERVISOR_RUNTIME_MAX_SLOTS];
	bool async_wait;
	bool dead;
	uint64_t next_process_identity;
	uint64_t active_process_identity;
	uint64_t provider_dead_identity;
	supervisor_runtime_reconcile_request_t reconcile_request;
	uint32_t reconcile_pending_count;
	uint64_t unenroll_identity;
	uint64_t enrollment_identities[8];
	uint64_t process_identities[8];
	uint64_t nonces[8];
	uint64_t orphan_process;
	uint32_t orphan_calls;
	supervisor_runtime_listener_plan_t plans[8];
} runtime_fake_t;

static int fake_spawn(void *opaque,
		const supervisor_runtime_spawn_request_t *request,
		supervisor_runtime_spawn_result_t *out) {
	runtime_fake_t *fake = opaque;
	fake->spawn_calls_by_slot[request->token.slot]++;
	uint32_t call = fake->spawn_calls++;
	fake->enrollment_identities[call] = request->enrollment_identity;
	fake->nonces[call] = request->instance_nonce;
	fake->plans[call] = request->listener_plan;
	if(fake->fail_spawns != 0) {
		fake->fail_spawns--;
		return -10;
	}
	if(fake->async_spawn) return SUPERVISOR_RUNTIME_OP_PENDING;
	if(request->token.slot == fake->idle_spawn_slot
			&& fake->idle_spawn_count != 0) {
		fake->idle_spawn_count--;
		return SUPERVISOR_RUNTIME_OP_IDLE;
	}
	uint64_t process_identity = ++fake->next_process_identity;
	fake->active_process_identity = process_identity;
	fake->process_identities[call] = process_identity;
	*out = (supervisor_runtime_spawn_result_t) {
		.process_handle = ++fake->next_handle,
		.process_identity = process_identity,
		.handles = { ++fake->next_handle },
		.handle_count = 1,
		.started = true,
	};
	out->contract_identity = request->contract_identity;
	out->contract_identity.target_process_identity = process_identity;
	return fake->spawn_error_after_start != 0
		? fake->spawn_error_after_start : SUPERVISOR_RUNTIME_OP_COMPLETE;
}

static supervisor_exit_record_t exit_record(uint64_t identity,
		uint16_t reason) {
	return (supervisor_exit_record_t) {
		.record_size = SUPERVISOR_EXIT_RECORD_SIZE,
		.record_version = SUPERVISOR_EXIT_RECORD_VERSION,
		.reason = reason,
		.process_identity = identity,
	};
}

static int fake_wait(void *opaque, uint64_t process,
		supervisor_runtime_token_t token,
		uint64_t wait_generation,
		supervisor_exit_record_t *out) {
	runtime_fake_t *fake = opaque;
	(void)token;
	(void)wait_generation;
	if(process == 0) return -20;
	fake->wait_calls++;
	if(fake->async_wait) return SUPERVISOR_RUNTIME_OP_PENDING;
	if(!fake->dead) return SUPERVISOR_RUNTIME_OP_IDLE;
	*out = exit_record(fake->active_process_identity, 7);
	return SUPERVISOR_RUNTIME_OP_COMPLETE;
}

static int fake_terminate(void *opaque, uint64_t process) {
	runtime_fake_t *fake = opaque;
	if(process == 0) return -30;
	fake->terminate_calls++;
	if(fake->terminate_error != 0) return fake->terminate_error;
	fake->dead = true;
	return 0;
}

static int fake_provider_dead(void *opaque, uint64_t identity, uint32_t reason) {
	runtime_fake_t *fake = opaque;
	if(identity == 0 || reason == 0) return -40;
	fake->provider_dead_calls++;
	fake->provider_dead_identity = identity;
	return 0;
}

static int fake_unenroll(void *opaque, uint64_t identity) {
	runtime_fake_t *fake = opaque;
	if(identity == 0) return -50;
	fake->unenroll_calls++;
	fake->unenroll_identity = identity;
	return 0;
}

static int fake_reconcile(void *opaque,
		const supervisor_runtime_reconcile_request_t *request) {
	runtime_fake_t *fake = opaque;
	fake->reconcile_calls++;
	fake->reconcile_request = *request;
	if(fake->reconcile_pending_count != 0) {
		fake->reconcile_pending_count--;
		return SUPERVISOR_RUNTIME_OP_IDLE;
	}
	return SUPERVISOR_RUNTIME_OP_COMPLETE;
}

static int fake_close(void *opaque, uint64_t handle) {
	runtime_fake_t *fake = opaque;
	if(handle == 0) return -60;
	fake->close_calls++;
	return 0;
}

static void fake_orphan(void *opaque,
		const supervisor_runtime_spawn_result_t *result) {
	runtime_fake_t *fake = opaque;
	fake->orphan_calls++;
	fake->orphan_process = result->process_handle;
}

static uint64_t fake_now(void *opaque) {
	return ((runtime_fake_t *)opaque)->now;
}

static const supervisor_runtime_ops_t fake_ops = {
	.spawn = fake_spawn,
	.process_wait_poll = fake_wait,
	.process_terminate = fake_terminate,
	.registry_provider_dead = fake_provider_dead,
	.service_reconcile = fake_reconcile,
	.registry_unenroll = fake_unenroll,
	.close_handle = fake_close,
	.orphan_reconcile = fake_orphan,
	.monotonic_now_ns = fake_now,
};

static bool make_runtime(supervisor_runtime_t *runtime,
		runtime_fake_t *fake, uint32_t budget) {
	supervisor_runtime_config_t config = {
		.contract_identity = {
			.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
			.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
			.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
			.supervisor_incarnation = 1,
			.issuer_identity = 0x1111,
			.package_digest = { 0x42, 0x43, 0x44, 0x45 },
		},
		.slot_count = 2,
		.restart_budget = budget,
		.base_backoff_ns = 10,
		.maximum_backoff_ns = 40,
		.stable_after_ns = 100,
		.enrollment_identity_seed = 1000,
		.nonce_seed = 2000,
	};
	TEST_CHECK(supervisor_runtime_init(runtime, &config, &fake_ops, fake)
		== SUPERVISOR_RUNTIME_OK);
	return true;
}

static bool step(supervisor_runtime_t *runtime, uint32_t slot) {
	bool progressed;
	TEST_CHECK(supervisor_runtime_step(runtime, slot, &progressed)
		== SUPERVISOR_RUNTIME_OK);
	return true;
}

static bool reconcile_to_backoff(supervisor_runtime_t *runtime,
		runtime_fake_t *fake, supervisor_runtime_token_t token) {
	TEST_CHECK(supervisor_runtime_fault(runtime, token, 9)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(runtime, token.slot));
	TEST_CHECK(step(runtime, token.slot));
	TEST_CHECK(runtime->slots[token.slot].exit_recorded
		&& runtime->slots[token.slot].state
			== SUPERVISOR_RUNTIME_RECONCILING);
	while(runtime->slots[token.slot].state
			== SUPERVISOR_RUNTIME_RECONCILING)
		TEST_CHECK(step(runtime, token.slot));
	TEST_CHECK(fake->provider_dead_calls != 0 && fake->unenroll_calls != 0);
	return true;
}

static bool lifecycle_and_generation_test(void) {
	runtime_fake_t fake = { .now = 1, .next_process_identity = 9000 };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 3));
	supervisor_runtime_token_t first;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 0x55, &first)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state
		== SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED);
	TEST_CHECK(runtime.slots[0].enrollment_identity
		!= runtime.slots[0].process_identity);
	TEST_CHECK(supervisor_runtime_mark_published(&runtime, first)
		== SUPERVISOR_RUNTIME_OK);
	fake.now = 101;
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_STABLE);
	TEST_CHECK(reconcile_to_backoff(&runtime, &fake, first));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_BACKOFF
		&& runtime.slots[0].backoff.attempts == 1
		&& runtime.slots[0].restart_at_ns
			== runtime.slots[0].backoff.next_restart_ns);
	TEST_CHECK(fake.provider_dead_identity == fake.enrollment_identities[0]
		&& fake.unenroll_identity == fake.enrollment_identities[0]
		&& fake.provider_dead_identity != fake.process_identities[0]);
	fake.now = runtime.slots[0].restart_at_ns;
	TEST_CHECK(step(&runtime, 0));
	supervisor_runtime_token_t second = {
		.slot = 0, .incarnation = runtime.slots[0].incarnation,
	};
	fake.dead = false;
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(fake.enrollment_identities[0] != fake.enrollment_identities[1]
		&& fake.process_identities[0] != fake.process_identities[1]
		&& fake.nonces[0] != fake.nonces[1]);
	TEST_CHECK(fake.plans[1].previous_generation == fake.plans[0].generation
		&& fake.plans[1].generation > fake.plans[1].previous_generation
		&& !fake.plans[1].redirect_old_sessions);
	supervisor_runtime_listener_plan_t plan;
	TEST_CHECK(supervisor_runtime_listener_plan(&runtime, second, &plan)
		== SUPERVISOR_RUNTIME_OK && !plan.redirect_old_sessions);
	return true;
}

static bool wait_record_barrier_and_fault_test(void) {
	runtime_fake_t fake = { .now = 1, .async_wait = true,
		.next_process_identity = 9000 };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(supervisor_runtime_fault(&runtime, token, 4)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_WAITING_DEAD
		&& runtime.slots[0].wait_pending && fake.provider_dead_calls == 0);
	supervisor_exit_record_t record = exit_record(
		runtime.slots[0].enrollment_identity, 4);
	uint64_t first_wait_generation = runtime.slots[0].wait_generation;
	TEST_CHECK(supervisor_runtime_wait_complete(&runtime, token,
		first_wait_generation, 0, &record)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(!runtime.slots[0].exit_recorded
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_WAITING_DEAD);
	TEST_CHECK(step(&runtime, 0) && runtime.slots[0].wait_pending);
	record = exit_record(runtime.slots[0].process_identity, 4);
	TEST_CHECK(supervisor_runtime_wait_complete(&runtime, token,
		first_wait_generation, 0, &record)
		== SUPERVISOR_RUNTIME_STALE_COMPLETION);
	TEST_CHECK(supervisor_runtime_wait_complete(&runtime, token,
		runtime.slots[0].wait_generation, 0, &record)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(runtime.slots[0].exit_recorded
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_RECONCILING);
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(fake.provider_dead_calls == 1);
	return true;
}

static bool live_process_poll_is_single_probe_test(void) {
	runtime_fake_t fake = { .next_process_identity = 9000 };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(&runtime, 0));
	bool progressed = true;
	TEST_CHECK(supervisor_runtime_step(&runtime, 0, &progressed)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(!progressed && fake.wait_calls == 1
		&& runtime.slots[0].state
			== SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED
		&& !runtime.slots[0].wait_pending);
	return true;
}

static bool restart_budget_and_stable_reset_test(void) {
	runtime_fake_t fake = { .fail_spawns = 3 };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_BACKOFF);
	fake.now = runtime.slots[0].backoff.next_restart_ns;
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_BACKOFF);
	fake.now = runtime.slots[0].backoff.next_restart_ns;
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_FAILED);

	fake = (runtime_fake_t) { .fail_spawns = 1 };
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(&runtime, 0));
	fake.now = runtime.slots[0].backoff.next_restart_ns;
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(step(&runtime, 0));
	token.incarnation = runtime.slots[0].incarnation;
	TEST_CHECK(supervisor_runtime_mark_published(&runtime, token)
		== SUPERVISOR_RUNTIME_OK);
	fake.now += 100;
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_STABLE
		&& runtime.slots[0].backoff.attempts == 0);
	return true;
}

static bool stale_completion_and_bounded_poll_test(void) {
	runtime_fake_t fake = { .async_spawn = true };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t old;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &old)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(supervisor_runtime_stop(&runtime, old)
		== SUPERVISOR_RUNTIME_OK);
	supervisor_runtime_token_t current;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 2, &current)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(runtime.slots[0].previous_listener_generation == 0
		&& runtime.slots[0].listener_generation == 1);
	uint32_t progressed;
	TEST_CHECK(supervisor_runtime_poll(&runtime, 1, &progressed)
		== SUPERVISOR_RUNTIME_OK && progressed == 1
		&& runtime.slots[0].spawn_pending);
	supervisor_runtime_spawn_result_t result = {
		.process_handle = 90, .process_identity = 9000,
		.handles = { 91 }, .handle_count = 1, .started = true,
	};
	result.contract_identity = runtime.slots[0].contract_identity;
	result.contract_identity.target_process_identity = result.process_identity;
	TEST_CHECK(supervisor_runtime_spawn_complete(&runtime, old, 0, &result)
		== SUPERVISOR_RUNTIME_STALE_COMPLETION
		&& fake.orphan_calls == 1 && fake.orphan_process == 90);
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_SPAWNING
		&& runtime.slots[0].incarnation == current.incarnation);
	TEST_CHECK(supervisor_runtime_spawn_complete(&runtime, current, 0, &result)
		== SUPERVISOR_RUNTIME_OK
		&& runtime.slots[0].state
			== SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED);
	return true;
}

static bool contract_identity_mismatch_rejected_test(void) {
	runtime_fake_t fake = { .async_spawn = true };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK && step(&runtime, 0));
	supervisor_runtime_spawn_result_t result = {
		.process_handle = 90, .process_identity = 9001, .started = true,
	};
	result.contract_identity = runtime.slots[0].contract_identity;
	result.contract_identity.target_process_identity = result.process_identity;
	result.contract_identity.package_digest[0] ^= 1;
	TEST_CHECK(supervisor_runtime_spawn_complete(&runtime, token, 0, &result)
		== SUPERVISOR_RUNTIME_STALE_COMPLETION
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_BACKOFF
		&& fake.orphan_calls == 1);

	fake = (runtime_fake_t) { .async_spawn = true };
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK && step(&runtime, 0));
	result.contract_identity = runtime.slots[0].contract_identity;
	result.contract_identity.target_process_identity = result.process_identity + 1;
	TEST_CHECK(supervisor_runtime_spawn_complete(&runtime, token, 0, &result)
		== SUPERVISOR_RUNTIME_STALE_COMPLETION
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_BACKOFF
		&& fake.orphan_calls == 1);
	return true;
}

static bool post_start_cleanup_debt_test(void) {
	runtime_fake_t fake = { .next_process_identity = 9000,
		.spawn_error_after_start = -77 };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_WAITING_DEAD
		&& runtime.slots[0].process_identity == 9001
		&& runtime.slots[0].last_error == -77
		&& runtime.slots[0].backoff.attempts == 0 && fake.spawn_calls == 1);
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(fake.terminate_calls == 1 && fake.wait_calls == 1
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_RECONCILING);
	while(runtime.slots[0].state == SUPERVISOR_RUNTIME_RECONCILING)
		TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_BACKOFF
		&& runtime.slots[0].backoff.attempts == 1 && fake.spawn_calls == 1);

	fake = (runtime_fake_t) { .next_process_identity = 9000,
		.async_spawn = true };
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK && step(&runtime, 0));
	supervisor_runtime_spawn_result_t result = {
		.process_handle = 90, .process_identity = 9001, .started = true,
	};
	result.contract_identity = runtime.slots[0].contract_identity;
	result.contract_identity.target_process_identity = result.process_identity;
	TEST_CHECK(supervisor_runtime_spawn_complete(&runtime, token, -88, &result)
		== SUPERVISOR_RUNTIME_OK
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_WAITING_DEAD
		&& runtime.slots[0].last_error == -88
		&& runtime.slots[0].backoff.attempts == 0 && fake.spawn_calls == 1);
	return true;
}

static bool terminate_error_does_not_block_wait_test(void) {
	const int terminal_errors[] = { -SYSCALL_EALREADY, -SYSCALL_EOBJCLOSED,
		-SYSCALL_EPEERDEAD, -SYSCALL_EKEYREVOKED };
	for(size_t i = 0; i < sizeof(terminal_errors) / sizeof(terminal_errors[0]); i++) {
		runtime_fake_t fake = { .next_process_identity = 9000,
			.terminate_error = terminal_errors[i], .dead = true };
		supervisor_runtime_t runtime;
		TEST_CHECK(make_runtime(&runtime, &fake, 2));
		supervisor_runtime_token_t token;
		TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
			== SUPERVISOR_RUNTIME_OK && step(&runtime, 0));
		TEST_CHECK(supervisor_runtime_fault(&runtime, token, 9)
			== SUPERVISOR_RUNTIME_OK && step(&runtime, 0));
		TEST_CHECK(fake.terminate_calls == 1 && fake.wait_calls == 1
			&& !runtime.slots[0].terminate_requested
			&& runtime.slots[0].state == SUPERVISOR_RUNTIME_RECONCILING);
	}
	runtime_fake_t fake = { .next_process_identity = 9000,
		.terminate_error = -SYSCALL_EIO, .dead = true };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK && step(&runtime, 0));
	TEST_CHECK(supervisor_runtime_fault(&runtime, token, 9)
		== SUPERVISOR_RUNTIME_OK && step(&runtime, 0));
	TEST_CHECK(fake.wait_calls == 1 && runtime.slots[0].last_error == -SYSCALL_EIO
		&& runtime.slots[0].terminate_requested
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_RECONCILING);
	return true;
}

static bool stop_reconciliation_does_not_record_failure_test(void) {
	runtime_fake_t fake = { .now = 50, .next_process_identity = 9000,
		.fail_spawns = 1 };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &token)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_BACKOFF
		&& runtime.slots[0].backoff.attempts == 1);
	fake.now = runtime.slots[0].restart_at_ns;
	TEST_CHECK(step(&runtime, 0));
	token.incarnation = runtime.slots[0].incarnation;
	TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(supervisor_runtime_stop(&runtime, token)
		== SUPERVISOR_RUNTIME_OK);
	while(runtime.slots[0].occupied)
		TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_STOPPED
		&& runtime.slots[0].backoff.restart_budget == 2
		&& runtime.slots[0].backoff.attempts == 1
		&& !runtime.slots[0].backoff.exhausted
		&& runtime.slots[0].restart_at_ns == 0
		&& fake.provider_dead_identity == fake.enrollment_identities[1]
		&& fake.unenroll_identity == fake.enrollment_identities[1]);
	return true;
}

static bool service_reconcile_order_and_retry_test(void) {
	runtime_fake_t fake = { .next_process_identity = 9000,
		.reconcile_pending_count = 1 };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start(&runtime, 1, 0x66, &token)
		== SUPERVISOR_RUNTIME_OK && step(&runtime, 1));
	TEST_CHECK(supervisor_runtime_fault(&runtime, token, 9)
		== SUPERVISOR_RUNTIME_OK && step(&runtime, 1));
	TEST_CHECK(runtime.slots[1].state == SUPERVISOR_RUNTIME_RECONCILING);
	TEST_CHECK(step(&runtime, 1) && fake.provider_dead_calls == 1
		&& fake.reconcile_calls == 0 && fake.unenroll_calls == 0);
	bool progressed = true;
	TEST_CHECK(supervisor_runtime_step(&runtime, 1, &progressed)
		== SUPERVISOR_RUNTIME_OK && !progressed
		&& fake.reconcile_calls == 1 && fake.unenroll_calls == 0
		&& !runtime.slots[1].service_reconcile_done);
	TEST_CHECK(step(&runtime, 1) && fake.reconcile_calls == 2
		&& fake.unenroll_calls == 0
		&& runtime.slots[1].service_reconcile_done);
	TEST_CHECK(fake.reconcile_request.token.slot == 1
		&& fake.reconcile_request.token.incarnation == token.incarnation
		&& fake.reconcile_request.service_cookie == 0x66
		&& fake.reconcile_request.enrollment_identity
			== runtime.slots[1].enrollment_identity
		&& fake.reconcile_request.process_identity
			== runtime.slots[1].process_identity
		&& fake.reconcile_request.death_reason == 7);
	TEST_CHECK(step(&runtime, 1) && fake.unenroll_calls == 1);
	return true;
}

static bool per_slot_policy_test(void) {
	runtime_fake_t fake = { .now = 10, .next_process_identity = 9000 };
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_policy_t policy = {
		.restart_budget = 7,
		.base_backoff_ns = 20,
		.maximum_backoff_ns = 80,
		.stable_after_ns = 250,
	};
	supervisor_runtime_token_t token;
	TEST_CHECK(supervisor_runtime_start_with_policy(&runtime, 1, 0x77,
		&policy, &token) == SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(runtime.slots[1].backoff.restart_budget == 7
		&& runtime.slots[1].backoff.base_backoff_ns == 20
		&& runtime.slots[1].backoff.maximum_backoff_ns == 80
		&& runtime.slots[1].stable_after_ns == 250);
	TEST_CHECK(step(&runtime, 1));
	TEST_CHECK(supervisor_runtime_mark_published(&runtime, token)
		== SUPERVISOR_RUNTIME_OK);
	fake.now = 259;
	TEST_CHECK(step(&runtime, 1)
		&& runtime.slots[1].state == SUPERVISOR_RUNTIME_RUNNING_PUBLISHED);
	fake.now = 260;
	TEST_CHECK(step(&runtime, 1)
		&& runtime.slots[1].state == SUPERVISOR_RUNTIME_STABLE);
	return true;
}

static bool idle_spawn_fairness_and_stop_test(void) {
	runtime_fake_t fake = {
		.next_process_identity = 9000,
		.idle_spawn_slot = 0,
		.idle_spawn_count = 3,
	};
	supervisor_runtime_t runtime;
	TEST_CHECK(make_runtime(&runtime, &fake, 2));
	supervisor_runtime_token_t first, second;
	TEST_CHECK(supervisor_runtime_start(&runtime, 0, 1, &first)
		== SUPERVISOR_RUNTIME_OK);
	TEST_CHECK(supervisor_runtime_start(&runtime, 1, 2, &second)
		== SUPERVISOR_RUNTIME_OK);
	uint32_t progressed = 0;
	TEST_CHECK(supervisor_runtime_poll(&runtime, 1, &progressed)
		== SUPERVISOR_RUNTIME_OK && progressed == 0
		&& runtime.slots[0].spawn_active
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_SPAWNING);
	TEST_CHECK(supervisor_runtime_poll(&runtime, 1, &progressed)
		== SUPERVISOR_RUNTIME_OK && progressed == 1
		&& runtime.slots[1].state
			== SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED
		&& fake.spawn_calls_by_slot[0] == 1
		&& fake.spawn_calls_by_slot[1] == 1);
	TEST_CHECK(supervisor_runtime_stop(&runtime, first)
		== SUPERVISOR_RUNTIME_OK && runtime.slots[0].occupied
		&& runtime.slots[0].state == SUPERVISOR_RUNTIME_SPAWNING);
	while(runtime.slots[0].state == SUPERVISOR_RUNTIME_SPAWNING)
		TEST_CHECK(step(&runtime, 0));
	TEST_CHECK(runtime.slots[0].state == SUPERVISOR_RUNTIME_WAITING_DEAD
		&& runtime.slots[0].terminate_requested
		&& fake.spawn_calls_by_slot[0] == 4);
	(void)second;
	return true;
}

bool supervisor_runtime_test(void) {
	return lifecycle_and_generation_test()
		&& live_process_poll_is_single_probe_test()
		&& wait_record_barrier_and_fault_test()
		&& restart_budget_and_stable_reset_test()
		&& stale_completion_and_bounded_poll_test()
		&& contract_identity_mismatch_rejected_test()
		&& post_start_cleanup_debt_test()
		&& terminate_error_does_not_block_wait_test()
		&& stop_reconciliation_does_not_record_failure_test()
		&& service_reconcile_order_and_retry_test()
		&& per_slot_policy_test() && idle_spawn_fairness_and_stop_test();
}

#ifdef SUPERVISOR_RUNTIME_TEST_MAIN
int main(void) {
	return supervisor_runtime_test() ? 0 : 1;
}
#endif
