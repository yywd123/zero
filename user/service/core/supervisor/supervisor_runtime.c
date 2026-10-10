#include <utils/memutils.h>

#include <service/experimental/supervisor_runtime.h>

#include <zero/abi.h>

static bool valid_ops(const supervisor_runtime_ops_t *ops) {
	return ops && ops->spawn && ops->process_wait_poll && ops->process_terminate
		&& ops->registry_provider_dead && ops->registry_unenroll
		&& ops->close_handle && ops->orphan_reconcile && ops->monotonic_now_ns;
}

static supervisor_runtime_slot_t *token_slot(
		supervisor_runtime_t *runtime, supervisor_runtime_token_t token) {
	if(!runtime || token.slot >= runtime->slot_count) return NULL;
	supervisor_runtime_slot_t *slot = &runtime->slots[token.slot];
	return slot->occupied && slot->incarnation == token.incarnation ? slot : NULL;
}

static supervisor_runtime_token_t slot_token(
		const supervisor_runtime_t *runtime,
		const supervisor_runtime_slot_t *slot) {
	return (supervisor_runtime_token_t) {
		.slot = (uint32_t)(slot - runtime->slots),
		.incarnation = slot->incarnation,
	};
}

static uint64_t next_nonzero(uint64_t *value) {
	(*value)++;
	if(*value == 0) (*value)++;
	return *value;
}

static void prepare_spawn(supervisor_runtime_t *runtime,
		supervisor_runtime_slot_t *slot) {
	slot->incarnation++;
	if(slot->incarnation == 0) slot->incarnation++;
	slot->contract_identity.supervisor_incarnation = slot->incarnation;
	slot->contract_identity.target_process_identity = 0;
	slot->enrollment_identity = next_nonzero(
		&runtime->next_enrollment_identity);
	slot->instance_nonce = next_nonzero(&runtime->next_nonce);
	slot->previous_listener_generation = slot->listener_generation;
	slot->listener_generation++;
	if(slot->listener_generation == 0) slot->listener_generation++;
	slot->process_handle = 0;
	slot->process_identity = 0;
	memset(slot->handles, 0, sizeof(slot->handles));
	slot->handle_count = 0;
	slot->close_cursor = 0;
	slot->published_at_ns = 0;
	slot->restart_at_ns = 0;
	memset(&slot->exit_record, 0, sizeof(slot->exit_record));
	slot->last_error = 0;
	slot->spawn_active = false;
	slot->spawn_pending = false;
	slot->wait_pending = false;
	slot->exit_recorded = false;
	slot->terminate_requested = false;
	slot->provider_dead_done = false;
	slot->service_reconcile_done = false;
	slot->unenroll_done = false;
	slot->state = SUPERVISOR_RUNTIME_SPAWNING;
}

static bool valid_spawn_result(const supervisor_runtime_spawn_result_t *result) {
	return result && result->process_handle != 0
		&& result->process_identity != 0
		&& result->started
		&& result->handle_count <= SUPERVISOR_RUNTIME_MAX_HANDLES;
}

static bool matching_spawn_identity(const supervisor_runtime_slot_t *slot,
		const supervisor_runtime_spawn_result_t *result) {
	return valid_spawn_result(result)
		&& zero_contract_identity_valid(&result->contract_identity)
		&& zero_contract_identity_immutable_equal(&slot->contract_identity,
			&result->contract_identity)
		&& result->contract_identity.supervisor_incarnation == slot->incarnation
		&& result->contract_identity.target_process_identity
			== result->process_identity;
}

static void reconcile_orphan(supervisor_runtime_t *runtime,
		const supervisor_runtime_spawn_result_t *result) {
	if(!runtime || !result || result->process_handle == 0) return;
	supervisor_runtime_spawn_result_t safe = *result;
	if(safe.handle_count > SUPERVISOR_RUNTIME_MAX_HANDLES) safe.handle_count = 0;
	runtime->ops.orphan_reconcile(runtime->ops_context, &safe);
}

static bool terminal_process_error(int error) {
	return error == -SYSCALL_EALREADY || (error == -SYSCALL_EOBJCLOSED || error == -SYSCALL_EPEERDEAD)
		|| error == -SYSCALL_EKEYREVOKED;
}

static void accept_spawn(supervisor_runtime_slot_t *slot,
		const supervisor_runtime_spawn_result_t *result) {
	slot->contract_identity.target_process_identity = result->process_identity;
	slot->process_handle = result->process_handle;
	slot->process_identity = result->process_identity;
	slot->handle_count = result->handle_count;
	memcpy(slot->handles, result->handles,
		result->handle_count * sizeof(result->handles[0]));
	slot->spawn_pending = false;
	slot->spawn_active = false;
	if(slot->stop_requested) {
		slot->terminate_requested = true;
		slot->state = SUPERVISOR_RUNTIME_WAITING_DEAD;
	} else {
		slot->state = SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED;
	}
}

static void schedule_failure(supervisor_runtime_t *runtime,
		supervisor_runtime_slot_t *slot, int error) {
	slot->last_error = error;
	slot->spawn_active = false;
	slot->spawn_pending = false;
	uint64_t restart_at;
	if(slot->stop_requested) {
		slot->state = SUPERVISOR_RUNTIME_STOPPED;
		slot->occupied = false;
	} else if(supervisor_record_failure(&slot->backoff,
			runtime->ops.monotonic_now_ns(runtime->ops_context), &restart_at)) {
		slot->restart_at_ns = restart_at;
		slot->state = SUPERVISOR_RUNTIME_BACKOFF;
	} else {
		slot->state = SUPERVISOR_RUNTIME_FAILED;
	}
}

static bool valid_exit_record(const supervisor_runtime_slot_t *slot,
		const supervisor_exit_record_t *record) {
	return record && record->record_size == SUPERVISOR_EXIT_RECORD_SIZE
		&& record->record_version == SUPERVISOR_EXIT_RECORD_VERSION
		&& record->process_identity == slot->process_identity;
}

static void accept_wait(supervisor_runtime_slot_t *slot,
		const supervisor_exit_record_t *record) {
	slot->exit_record = *record;
	slot->exit_recorded = true;
	slot->wait_pending = false;
	slot->death_reason = record->reason;
	slot->state = SUPERVISOR_RUNTIME_RECONCILING;
}

supervisor_runtime_status_t supervisor_runtime_init(
		supervisor_runtime_t *runtime,
		const supervisor_runtime_config_t *config,
		const supervisor_runtime_ops_t *ops, void *ops_context) {
	if(!runtime || !config || !valid_ops(ops) || config->slot_count == 0
			|| config->slot_count > SUPERVISOR_RUNTIME_MAX_SLOTS
			|| config->maximum_backoff_ns < config->base_backoff_ns
			|| !zero_contract_identity_valid(&config->contract_identity))
		return SUPERVISOR_RUNTIME_INVALID_ARGUMENT;
	memset(runtime, 0, sizeof(*runtime));
	runtime->ops = *ops;
	runtime->ops_context = ops_context;
	runtime->contract_identity = config->contract_identity;
	runtime->slot_count = config->slot_count;
	runtime->restart_budget = config->restart_budget;
	runtime->base_backoff_ns = config->base_backoff_ns;
	runtime->maximum_backoff_ns = config->maximum_backoff_ns;
	runtime->stable_after_ns = config->stable_after_ns;
	runtime->next_enrollment_identity = config->enrollment_identity_seed;
	runtime->next_nonce = config->nonce_seed;
	for(uint32_t i = 0; i < runtime->slot_count; i++)
		runtime->slots[i].state = SUPERVISOR_RUNTIME_STOPPED;
	return SUPERVISOR_RUNTIME_OK;
}

supervisor_runtime_status_t supervisor_runtime_start(
		supervisor_runtime_t *runtime, uint32_t slot_index,
		uint64_t service_cookie, supervisor_runtime_token_t *out_token) {
	if(!runtime) return SUPERVISOR_RUNTIME_INVALID_ARGUMENT;
	supervisor_runtime_policy_t policy = {
		.restart_budget = runtime->restart_budget,
		.base_backoff_ns = runtime->base_backoff_ns,
		.maximum_backoff_ns = runtime->maximum_backoff_ns,
		.stable_after_ns = runtime->stable_after_ns,
	};
	return supervisor_runtime_start_with_policy(runtime, slot_index,
		service_cookie, &policy, out_token);
}

supervisor_runtime_status_t supervisor_runtime_start_with_policy(
		supervisor_runtime_t *runtime, uint32_t slot_index,
		uint64_t service_cookie, const supervisor_runtime_policy_t *policy,
		supervisor_runtime_token_t *out_token) {
	if(!runtime || !policy || slot_index >= runtime->slot_count
			|| service_cookie == 0
			|| policy->maximum_backoff_ns < policy->base_backoff_ns)
		return SUPERVISOR_RUNTIME_INVALID_ARGUMENT;
	supervisor_runtime_slot_t *slot = &runtime->slots[slot_index];
	if(slot->occupied) return SUPERVISOR_RUNTIME_BAD_STATE;
	uint32_t incarnation = slot->incarnation;
	uint64_t listener_generation = slot->service_cookie == service_cookie
		? slot->listener_generation : 0;
	memset(slot, 0, sizeof(*slot));
	slot->incarnation = incarnation;
	slot->listener_generation = listener_generation;
	slot->stable_after_ns = policy->stable_after_ns;
	slot->occupied = true;
	slot->service_cookie = service_cookie;
	slot->contract_identity = runtime->contract_identity;
	supervisor_init(&slot->backoff, policy->restart_budget,
		policy->base_backoff_ns, policy->maximum_backoff_ns);
	prepare_spawn(runtime, slot);
	if(out_token) *out_token = slot_token(runtime, slot);
	return SUPERVISOR_RUNTIME_OK;
}

supervisor_runtime_status_t supervisor_runtime_stop(
		supervisor_runtime_t *runtime, supervisor_runtime_token_t token) {
	supervisor_runtime_slot_t *slot = token_slot(runtime, token);
	if(!slot) return SUPERVISOR_RUNTIME_STALE_COMPLETION;
	slot->stop_requested = true;
	if((slot->state == SUPERVISOR_RUNTIME_SPAWNING && !slot->spawn_active
			&& !slot->spawn_pending)
			|| slot->state == SUPERVISOR_RUNTIME_BACKOFF
			|| slot->state == SUPERVISOR_RUNTIME_FAILED) {
		slot->state = SUPERVISOR_RUNTIME_STOPPED;
		slot->occupied = false;
	} else if(slot->state == SUPERVISOR_RUNTIME_SPAWNING) {
		return SUPERVISOR_RUNTIME_OK;
	} else if(slot->state != SUPERVISOR_RUNTIME_RECONCILING
			&& slot->state != SUPERVISOR_RUNTIME_WAITING_DEAD) {
		slot->terminate_requested = true;
		slot->state = SUPERVISOR_RUNTIME_WAITING_DEAD;
	}
	return SUPERVISOR_RUNTIME_OK;
}

supervisor_runtime_status_t supervisor_runtime_fault(
		supervisor_runtime_t *runtime, supervisor_runtime_token_t token,
		uint32_t reason) {
	supervisor_runtime_slot_t *slot = token_slot(runtime, token);
	if(!slot) return SUPERVISOR_RUNTIME_STALE_COMPLETION;
	if(slot->state != SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED
			&& slot->state != SUPERVISOR_RUNTIME_RUNNING_PUBLISHED
			&& slot->state != SUPERVISOR_RUNTIME_STABLE)
		return SUPERVISOR_RUNTIME_BAD_STATE;
	slot->death_reason = reason;
	slot->terminate_requested = true;
	slot->state = SUPERVISOR_RUNTIME_WAITING_DEAD;
	return SUPERVISOR_RUNTIME_OK;
}

supervisor_runtime_status_t supervisor_runtime_mark_published(
		supervisor_runtime_t *runtime, supervisor_runtime_token_t token) {
	supervisor_runtime_slot_t *slot = token_slot(runtime, token);
	if(!slot) return SUPERVISOR_RUNTIME_STALE_COMPLETION;
	if(slot->state != SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED)
		return SUPERVISOR_RUNTIME_BAD_STATE;
	slot->published_at_ns = runtime->ops.monotonic_now_ns(runtime->ops_context);
	slot->state = SUPERVISOR_RUNTIME_RUNNING_PUBLISHED;
	return SUPERVISOR_RUNTIME_OK;
}

supervisor_runtime_status_t supervisor_runtime_spawn_complete(
		supervisor_runtime_t *runtime, supervisor_runtime_token_t token,
		int operation_error, const supervisor_runtime_spawn_result_t *result) {
	supervisor_runtime_slot_t *slot = token_slot(runtime, token);
	if(!slot || slot->state != SUPERVISOR_RUNTIME_SPAWNING
			|| !slot->spawn_pending) {
		reconcile_orphan(runtime, result);
		return SUPERVISOR_RUNTIME_STALE_COMPLETION;
	}
	if(matching_spawn_identity(slot, result)) {
		accept_spawn(slot, result);
		if(operation_error != 0) {
			slot->last_error = operation_error;
			slot->terminate_requested = true;
			slot->state = SUPERVISOR_RUNTIME_WAITING_DEAD;
		}
	} else {
		slot->spawn_pending = false;
		reconcile_orphan(runtime, result);
		schedule_failure(runtime, slot, operation_error != 0 ? operation_error : -1);
		return SUPERVISOR_RUNTIME_STALE_COMPLETION;
	}
	return SUPERVISOR_RUNTIME_OK;
}

supervisor_runtime_status_t supervisor_runtime_wait_complete(
		supervisor_runtime_t *runtime, supervisor_runtime_token_t token,
		uint64_t wait_generation, int operation_error,
		const supervisor_exit_record_t *record) {
	supervisor_runtime_slot_t *slot = token_slot(runtime, token);
	if(!slot || !slot->wait_pending || wait_generation == 0
			|| slot->wait_generation != wait_generation)
		return SUPERVISOR_RUNTIME_STALE_COMPLETION;
	if(operation_error != 0 || !valid_exit_record(slot, record)) {
		slot->wait_pending = false;
		slot->last_error = operation_error != 0 ? operation_error : -1;
		return SUPERVISOR_RUNTIME_OK;
	}
	accept_wait(slot, record);
	return SUPERVISOR_RUNTIME_OK;
}

static bool step_spawn(supervisor_runtime_t *runtime,
		supervisor_runtime_slot_t *slot) {
	if(slot->spawn_pending) return false;
	supervisor_runtime_spawn_request_t request = {
		.token = slot_token(runtime, slot),
		.contract_identity = slot->contract_identity,
		.service_cookie = slot->service_cookie,
		.enrollment_identity = slot->enrollment_identity,
		.instance_nonce = slot->instance_nonce,
		.listener_plan = {
			.previous_generation = slot->previous_listener_generation,
			.generation = slot->listener_generation,
			.redirect_old_sessions = false,
		},
	};
	supervisor_runtime_spawn_result_t result = {0};
	int operation = runtime->ops.spawn(runtime->ops_context, &request, &result);
	if(operation < 0 && matching_spawn_identity(slot, &result)) {
		accept_spawn(slot, &result);
		slot->last_error = operation;
		slot->terminate_requested = true;
		slot->state = SUPERVISOR_RUNTIME_WAITING_DEAD;
	} else if(operation < 0) {
		reconcile_orphan(runtime, &result);
		schedule_failure(runtime, slot, operation);
	}
	else if(operation == SUPERVISOR_RUNTIME_OP_COMPLETE) {
		if(matching_spawn_identity(slot, &result)) accept_spawn(slot, &result);
		else {
			reconcile_orphan(runtime, &result);
			schedule_failure(runtime, slot, -1);
		}
	} else if(operation == SUPERVISOR_RUNTIME_OP_PENDING) {
		slot->spawn_active = true;
		slot->spawn_pending = true;
	} else if(operation == SUPERVISOR_RUNTIME_OP_IDLE) {
		slot->spawn_active = true;
	} else {
		schedule_failure(runtime, slot, -1);
	}
	return operation != SUPERVISOR_RUNTIME_OP_IDLE;
}

static bool step_wait(supervisor_runtime_t *runtime,
		supervisor_runtime_slot_t *slot) {
	bool progressed = false;
	if(slot->terminate_requested) {
		int error = runtime->ops.process_terminate(runtime->ops_context,
			slot->process_handle);
		if(error == 0 || terminal_process_error(error)) {
			slot->terminate_requested = false;
			progressed = true;
		} else slot->last_error = error;
	}
	if(slot->wait_pending) return progressed;
	slot->wait_generation++;
	if(slot->wait_generation == 0) slot->wait_generation++;
	supervisor_exit_record_t record = {0};
	int operation = runtime->ops.process_wait_poll(runtime->ops_context,
		slot->process_handle, slot_token(runtime, slot), slot->wait_generation,
		&record);
	if(operation < 0) slot->last_error = operation;
	else if(operation == SUPERVISOR_RUNTIME_OP_COMPLETE) {
		if(valid_exit_record(slot, &record)) accept_wait(slot, &record);
		else slot->last_error = -1;
	} else if(operation == SUPERVISOR_RUNTIME_OP_PENDING) {
		slot->wait_pending = true;
	} else if(operation != SUPERVISOR_RUNTIME_OP_IDLE) {
		slot->last_error = -1;
	}
	return progressed || operation == SUPERVISOR_RUNTIME_OP_COMPLETE
		|| operation == SUPERVISOR_RUNTIME_OP_PENDING;
}

static bool step_reconcile(supervisor_runtime_t *runtime,
		supervisor_runtime_slot_t *slot) {
	if(!slot->exit_recorded) return false;
	if(!slot->provider_dead_done) {
		int error = runtime->ops.registry_provider_dead(runtime->ops_context,
			slot->enrollment_identity, slot->death_reason);
		if(error == 0) {
			slot->provider_dead_done = true;
			return true;
		}
		slot->last_error = error;
		return false;
	}
	if(!slot->service_reconcile_done) {
		if(!runtime->ops.service_reconcile) {
			slot->service_reconcile_done = true;
			return true;
		}
		supervisor_runtime_reconcile_request_t request = {
			.token = slot_token(runtime, slot),
			.contract_identity = slot->contract_identity,
			.service_cookie = slot->service_cookie,
			.enrollment_identity = slot->enrollment_identity,
			.process_handle = slot->process_handle,
			.process_identity = slot->process_identity,
			.death_reason = slot->death_reason,
		};
		int operation = runtime->ops.service_reconcile(runtime->ops_context,
			&request);
		if(operation == SUPERVISOR_RUNTIME_OP_COMPLETE)
			slot->service_reconcile_done = true;
		else if(operation < 0) slot->last_error = operation;
		else if(operation != SUPERVISOR_RUNTIME_OP_IDLE)
			slot->last_error = -1;
		return operation == SUPERVISOR_RUNTIME_OP_COMPLETE;
	}
	if(!slot->unenroll_done) {
		int error = runtime->ops.registry_unenroll(runtime->ops_context,
			slot->enrollment_identity);
		if(error == 0) {
			slot->unenroll_done = true;
			return true;
		}
		slot->last_error = error;
		return false;
	}
	if(slot->close_cursor < slot->handle_count) {
		uint64_t handle = slot->handles[slot->close_cursor];
		int error = handle == 0 ? 0 : runtime->ops.close_handle(
			runtime->ops_context, handle);
		if(error == 0) {
			slot->close_cursor++;
			return true;
		}
		slot->last_error = error;
		return false;
	}
	if(slot->process_handle != 0) {
		int error = runtime->ops.close_handle(runtime->ops_context,
			slot->process_handle);
		if(error == 0) {
			slot->process_handle = 0;
			return true;
		}
		slot->last_error = error;
		return false;
	}
	if(slot->stop_requested) {
		slot->state = SUPERVISOR_RUNTIME_STOPPED;
		slot->occupied = false;
	} else {
		schedule_failure(runtime, slot, slot->last_error);
	}
	return true;
}

supervisor_runtime_status_t supervisor_runtime_step(
		supervisor_runtime_t *runtime, uint32_t slot_index,
		bool *out_progressed) {
	if(!runtime || slot_index >= runtime->slot_count)
		return SUPERVISOR_RUNTIME_INVALID_ARGUMENT;
	supervisor_runtime_slot_t *slot = &runtime->slots[slot_index];
	bool progressed = false;
	if(!slot->occupied) goto done;
	switch(slot->state) {
		case SUPERVISOR_RUNTIME_SPAWNING:
			progressed = step_spawn(runtime, slot);
			break;
		case SUPERVISOR_RUNTIME_RUNNING_UNPUBLISHED:
		case SUPERVISOR_RUNTIME_STABLE:
			progressed = step_wait(runtime, slot);
			break;
		case SUPERVISOR_RUNTIME_RUNNING_PUBLISHED: {
			uint64_t now = runtime->ops.monotonic_now_ns(runtime->ops_context);
			if(now >= slot->published_at_ns
				&& now - slot->published_at_ns >= slot->stable_after_ns) {
				supervisor_record_stable(&slot->backoff);
				slot->state = SUPERVISOR_RUNTIME_STABLE;
				progressed = true;
			} else progressed = step_wait(runtime, slot);
			break;
		}
		case SUPERVISOR_RUNTIME_WAITING_DEAD:
			progressed = step_wait(runtime, slot);
			break;
		case SUPERVISOR_RUNTIME_RECONCILING:
			progressed = step_reconcile(runtime, slot);
			break;
		case SUPERVISOR_RUNTIME_BACKOFF:
			if(runtime->ops.monotonic_now_ns(runtime->ops_context)
					>= slot->restart_at_ns) {
				prepare_spawn(runtime, slot);
				progressed = true;
			}
			break;
		case SUPERVISOR_RUNTIME_FAILED:
		case SUPERVISOR_RUNTIME_STOPPED:
			break;
	}
done:
	if(out_progressed) *out_progressed = progressed;
	return SUPERVISOR_RUNTIME_OK;
}

supervisor_runtime_status_t supervisor_runtime_poll(
		supervisor_runtime_t *runtime, uint32_t budget,
		uint32_t *out_progressed) {
	if(!runtime) return SUPERVISOR_RUNTIME_INVALID_ARGUMENT;
	uint32_t progressed_count = 0;
	for(uint32_t i = 0; i < budget; i++) {
		uint32_t slot = runtime->poll_cursor++ % runtime->slot_count;
		bool progressed;
		supervisor_runtime_step(runtime, slot, &progressed);
		if(progressed) progressed_count++;
	}
	if(out_progressed) *out_progressed = progressed_count;
	return SUPERVISOR_RUNTIME_OK;
}

supervisor_runtime_status_t supervisor_runtime_listener_plan(
		const supervisor_runtime_t *runtime,
		supervisor_runtime_token_t token,
		supervisor_runtime_listener_plan_t *out_plan) {
	if(!runtime || !out_plan || token.slot >= runtime->slot_count)
		return SUPERVISOR_RUNTIME_INVALID_ARGUMENT;
	const supervisor_runtime_slot_t *slot = &runtime->slots[token.slot];
	if(!slot->occupied || slot->incarnation != token.incarnation)
		return SUPERVISOR_RUNTIME_STALE_COMPLETION;
	*out_plan = (supervisor_runtime_listener_plan_t) {
		.previous_generation = slot->previous_listener_generation,
		.generation = slot->listener_generation,
		.redirect_old_sessions = false,
	};
	return SUPERVISOR_RUNTIME_OK;
}
