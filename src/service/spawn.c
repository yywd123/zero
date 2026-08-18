#include <utils/memutils.h>

#include <service/experimental/spawn.h>

static bool valid_ops(const spawn_ops_t *ops) {
	return ops && ops->process_create && ops->segment_create
		&& ops->stack_create && ops->bootstrap_create && ops->thread_create
		&& ops->bootstrap_patch && ops->bootstrap_finalize
		&& ops->cap_install_prepare && ops->cap_branch_commit
		&& ops->cap_branch_rollback && ops->process_inspect && ops->thread_start
		&& ops->process_terminate && ops->process_wait && ops->local_close;
}

static spawn_status_t request_support_status(const spawn_request_t *request) {
	for(uint32_t i = 0; i < request->cap_install_count; i++) {
		const spawn_cap_install_t *install = &request->cap_installs[i];
		if(install->expected_object_type > SPAWN_OBJECT_RESOURCE_DOMAIN)
			return SPAWN_INVALID_ARGUMENT;
		if(install->source == SPAWN_CAP_SOURCE_PROCESS_SELF
				&& install->expected_object_type != 0
				&& install->expected_object_type != SPAWN_OBJECT_PROCESS)
			return SPAWN_INVALID_ARGUMENT;
		if(install->source == SPAWN_CAP_SOURCE_THREAD_SELF
				&& install->expected_object_type != 0
				&& install->expected_object_type != SPAWN_OBJECT_THREAD)
			return SPAWN_INVALID_ARGUMENT;
	}
	return SPAWN_OK;
}

static bool valid_cap_installs(const spawn_request_t *request,
		bool require_sources) {
	for(uint32_t i = 0; i < request->cap_install_count; i++) {
		const spawn_cap_install_t *install = &request->cap_installs[i];
		if(install->reserved != 0 || install->rights == 0
				|| (install->operation != SPAWN_CAP_DERIVE
					&& install->operation != SPAWN_CAP_MOVE)
				|| install->source > SPAWN_CAP_SOURCE_THREAD_SELF
				|| (require_sources
					&& install->source == SPAWN_CAP_SOURCE_HANDLE
					&& install->source_handle == 0)
				|| (install->source != SPAWN_CAP_SOURCE_HANDLE
					&& install->source_handle != 0)
				|| (install->bootstrap_tag != 0
					&& ((install->bootstrap_tag & 7U) != 0
						|| install->bootstrap_tag > request->bootstrap_size
						|| request->bootstrap_size - install->bootstrap_tag
							< sizeof(uint64_t)))) return false;
	}
	return true;
}

static bool valid_request(const spawn_request_t *request) {
	if(!request || !request->image_bytes || !request->image
			|| !zero_contract_identity_valid(&request->contract_identity)
			|| request->image_size == 0 || request->image->segment_count == 0
			|| request->image->segment_count
				> ZERO_EXPERIMENTAL_NATIVE_IMAGE_MAX_SEGMENTS
			|| request->stack_size == 0 || request->bootstrap_size == 0
			|| !request->bootstrap_bytes) return false;
	uint64_t stack_end;
	if(__builtin_add_overflow(request->stack_address, request->stack_size,
			&stack_end) || request->stack_pointer <= request->stack_address
			|| request->stack_pointer > stack_end
			|| (request->stack_pointer & 15U) != 0) return false;
	if(request->cap_install_count > SPAWN_MAX_CAP_INSTALLS
			|| (request->cap_install_count != 0 && !request->cap_installs))
		return false;
	if(!!request->prepare_start != !!request->prepare_start_abort
			|| !!request->prepare_start != !!request->prepare_start_commit)
		return false;
	return valid_cap_installs(request, request->prepare_start == NULL);
}

static bool ledger_add(spawn_transaction_t *transaction,
		spawn_resource_type_t type, uint64_t handle) {
	if(handle == 0 || transaction->ledger_count >= SPAWN_LEDGER_CAPACITY)
		return false;
	transaction->ledger[transaction->ledger_count++] =
		(spawn_ledger_entry_t) { .handle = handle, .type = type,
			.occupied = true };
	return true;
}

static int cleanup_local(spawn_transaction_t *transaction,
		const spawn_ops_t *ops, void *context, bool keep_process) {
	int first_error = 0;
	for(uint32_t i = transaction->ledger_count; i > 0; i--) {
		spawn_ledger_entry_t *entry = &transaction->ledger[i - 1];
		if(!entry->occupied
				|| (keep_process && entry->type == SPAWN_RESOURCE_PROCESS))
			continue;
		int error = entry->type == SPAWN_RESOURCE_CAP_BRANCH
			? (transaction->started
				? ops->cap_branch_commit(context, entry->handle)
				: ops->cap_branch_rollback(context, entry->handle,
					&entry->rollback_revoke_complete))
			: ops->local_close(context, entry->type, entry->handle);
		if(error == 0) entry->occupied = false;
		else if(first_error == 0) first_error = error;
	}
	return first_error;
}

static int cleanup_process(spawn_transaction_t *transaction,
		const spawn_ops_t *ops, void *context) {
	for(uint32_t i = 0; i < transaction->ledger_count; i++) {
		spawn_ledger_entry_t *entry = &transaction->ledger[i];
		if(!entry->occupied || entry->type != SPAWN_RESOURCE_PROCESS) continue;
		int error = ops->local_close(context, entry->type, entry->handle);
		if(error == 0) entry->occupied = false;
		return error;
	}
	return 0;
}

static void record_cleanup_debt(const spawn_transaction_t *transaction,
		spawn_result_t *result) {
	result->cleanup_handle_count = 0;
	for(uint32_t i = 0; i < transaction->ledger_count; i++) {
		const spawn_ledger_entry_t *entry = &transaction->ledger[i];
		if(entry->occupied && entry->type != SPAWN_RESOURCE_PROCESS)
			result->cleanup_handles[result->cleanup_handle_count++] = entry->handle;
	}
}

static int rollback_before_start(spawn_transaction_t *transaction,
		const spawn_ops_t *ops, void *context) {
	int first_error = 0;
	if(transaction->prepare_start_pending) {
		int error = transaction->prepare_start_abort(
			transaction->prepare_start_context);
		if(error == 0) transaction->prepare_start_pending = false;
		else first_error = error;
	}
	int local_error = cleanup_local(transaction, ops, context, true);
	if(first_error == 0) first_error = local_error;
	if(!transaction->process_created) return first_error;
	if(!transaction->terminate_accepted) {
		int error = ops->process_terminate(context, transaction->process_handle);
		if(error != 0) return first_error != 0 ? first_error : error;
		transaction->terminate_accepted = true;
	}
	if(!transaction->process_waited) {
		int error = ops->process_wait(context, transaction->process_handle);
		if(error != 0) return first_error != 0 ? first_error : error;
		transaction->process_waited = true;
	}
	int error = cleanup_process(transaction, ops, context);
	return first_error != 0 ? first_error : error;
}

static spawn_status_t publish(spawn_transaction_t *transaction,
		spawn_result_t *out_result, spawn_status_t status) {
	*out_result = transaction->result;
	return status;
}

static spawn_status_t finish(spawn_transaction_t *transaction,
		spawn_result_t *out_result, spawn_status_t status) {
	transaction->terminal_status = status;
	transaction->finished = true;
	transaction->state = status == SPAWN_OK
		? SPAWN_TRANSACTION_COMPLETE : SPAWN_TRANSACTION_FAILED;
	return publish(transaction, out_result, status);
}

static spawn_status_t start_rollback(spawn_transaction_t *transaction,
		spawn_result_t *out_result, spawn_stage_t stage, int error) {
	transaction->result.failure_stage = stage;
	transaction->result.operation_error = error;
	transaction->cleanup_cursor = transaction->ledger_count;
	transaction->state = SPAWN_TRANSACTION_ROLLBACK_PREPARE_ABORT;
	return publish(transaction, out_result, SPAWN_IN_PROGRESS);
}

static void copy_installs(spawn_transaction_t *transaction) {
	if(transaction->request.cap_install_count != 0)
		memcpy(transaction->cap_installs, transaction->request.cap_installs,
			transaction->request.cap_install_count
				* sizeof(transaction->cap_installs[0]));
	transaction->request.cap_installs = transaction->cap_installs;
	transaction->installs_copied = true;
}

static spawn_ledger_entry_t *next_cleanup_entry(
		spawn_transaction_t *transaction) {
	while(transaction->cleanup_cursor != 0) {
		spawn_ledger_entry_t *entry =
			&transaction->ledger[--transaction->cleanup_cursor];
		if(entry->occupied && entry->type != SPAWN_RESOURCE_PROCESS) return entry;
	}
	return NULL;
}

void spawn_transaction_init(spawn_transaction_t *transaction) {
	if(transaction) memset(transaction, 0, sizeof(*transaction));
}

spawn_status_t spawn_transaction_begin(spawn_transaction_t *transaction,
		const spawn_request_t *request, const spawn_ops_t *ops,
		void *ops_context) {
	if(!transaction || !valid_ops(ops) || !valid_request(request))
		return SPAWN_INVALID_ARGUMENT;
	spawn_status_t support_status = request_support_status(request);
	if(support_status != SPAWN_OK) return support_status;
	if(transaction->begun || transaction->ledger_count != 0
			|| transaction->process_created || transaction->finished)
		return SPAWN_BAD_STATE;
	for(uint32_t i = 0; i < request->cap_install_count; i++)
		if(request->cap_installs[i].operation == SPAWN_CAP_MOVE)
			return SPAWN_MOVE_REJECTED;
	transaction->request = *request;
	transaction->result.contract_identity = request->contract_identity;
	transaction->image = *request->image;
	transaction->request.image = &transaction->image;
	transaction->ops = *ops;
	transaction->ops_context = ops_context;
	transaction->state = SPAWN_TRANSACTION_PROCESS_CREATE;
	transaction->begun = true;
	if(!request->prepare_start) copy_installs(transaction);
	return SPAWN_IN_PROGRESS;
}

spawn_status_t spawn_transaction_step(spawn_transaction_t *transaction,
		spawn_result_t *out_result) {
	if(!transaction || !out_result || !transaction->begun
			|| transaction->finished) return SPAWN_BAD_STATE;
	spawn_request_t *request = &transaction->request;
	spawn_ops_t *ops = &transaction->ops;
	void *context = transaction->ops_context;
	uint64_t handle = 0;
	int error = 0;

	switch(transaction->state) {
	case SPAWN_TRANSACTION_PROCESS_CREATE:
		error = ops->process_create(context, request->audit_cookie, &handle);
		if(error != 0) {
			transaction->result.failure_stage = SPAWN_STAGE_PROCESS;
			transaction->result.operation_error = error;
			return finish(transaction, out_result, SPAWN_BACKEND_ERROR);
		}
		transaction->process_handle = handle;
		transaction->process_created = true;
		if(!ledger_add(transaction, SPAWN_RESOURCE_PROCESS, handle))
			return start_rollback(transaction, out_result, SPAWN_STAGE_PROCESS, -1);
		transaction->state = SPAWN_TRANSACTION_SEGMENT_CREATE;
		break;
	case SPAWN_TRANSACTION_SEGMENT_CREATE:
		if(transaction->segment_index >= request->image->segment_count) {
			transaction->state = SPAWN_TRANSACTION_STACK_CREATE;
			return spawn_transaction_step(transaction, out_result);
		}
		error = ops->segment_create(context, transaction->process_handle,
			request->image_bytes, request->image_size,
			&request->image->segments[transaction->segment_index], &handle);
		if((handle != 0 && !ledger_add(transaction, SPAWN_RESOURCE_SEGMENT,
				handle)) || error != 0)
			return start_rollback(transaction, out_result, SPAWN_STAGE_SEGMENT,
				error != 0 ? error : -1);
		transaction->segment_index++;
		break;
	case SPAWN_TRANSACTION_STACK_CREATE:
		error = ops->stack_create(context, transaction->process_handle,
			request->stack_address, request->stack_size, &handle);
		if(error != 0 || !ledger_add(transaction, SPAWN_RESOURCE_STACK, handle))
			return start_rollback(transaction, out_result, SPAWN_STAGE_STACK,
				error != 0 ? error : -1);
		transaction->state = SPAWN_TRANSACTION_BOOTSTRAP_CREATE;
		break;
	case SPAWN_TRANSACTION_BOOTSTRAP_CREATE:
		error = ops->bootstrap_create(context, transaction->process_handle,
			request->bootstrap_address, request->bootstrap_bytes,
			request->bootstrap_size, &handle);
		if((handle != 0 && !ledger_add(transaction, SPAWN_RESOURCE_BOOTSTRAP,
				handle)) || error != 0)
			return start_rollback(transaction, out_result, SPAWN_STAGE_BOOTSTRAP,
				error != 0 ? error : -1);
		transaction->bootstrap_handle = handle;
		transaction->state = SPAWN_TRANSACTION_THREAD_CREATE;
		break;
	case SPAWN_TRANSACTION_THREAD_CREATE:
		error = ops->thread_create(context, transaction->process_handle,
			request->image->entry_point, request->stack_pointer,
			request->stack_address, request->stack_size, request->bootstrap_address,
			request->bootstrap_size, request->fs_base, &handle);
		if(error != 0 || !ledger_add(transaction, SPAWN_RESOURCE_THREAD, handle))
			return start_rollback(transaction, out_result, SPAWN_STAGE_THREAD,
				error != 0 ? error : -1);
		transaction->thread_handle = handle;
		transaction->state = SPAWN_TRANSACTION_PROCESS_INSPECT;
		break;
	case SPAWN_TRANSACTION_PROCESS_INSPECT:
		error = ops->process_inspect(context, transaction->process_handle,
			&transaction->result.process_identity);
		if(error != 0 || transaction->result.process_identity == 0)
			return start_rollback(transaction, out_result, SPAWN_STAGE_PROCESS,
				error != 0 ? error : -1);
		transaction->result.contract_identity.target_process_identity =
			transaction->result.process_identity;
		transaction->state = request->prepare_start
			? SPAWN_TRANSACTION_PREPARE_START : SPAWN_TRANSACTION_CAP_PREPARE;
		break;
	case SPAWN_TRANSACTION_PREPARE_START:
		transaction->prepare_start_pending = true;
		transaction->prepare_start_abort = request->prepare_start_abort;
		transaction->prepare_start_context = request->prepare_start_context;
		error = request->prepare_start(request->prepare_start_context,
			transaction->process_handle, transaction->result.process_identity);
		if(error == SPAWN_OPERATION_PENDING) break;
		if(error != 0 || !valid_cap_installs(request, true))
			return start_rollback(transaction, out_result, SPAWN_STAGE_BOOTSTRAP,
				error != 0 ? error : -1);
		copy_installs(transaction);
		transaction->state = SPAWN_TRANSACTION_CAP_PREPARE;
		break;
	case SPAWN_TRANSACTION_CAP_PREPARE: {
		if(transaction->cap_index >= request->cap_install_count) {
			transaction->state = SPAWN_TRANSACTION_BOOTSTRAP_FINALIZE;
			return spawn_transaction_step(transaction, out_result);
		}
		uint64_t branch = 0;
		uint64_t child_handle = 0;
		const spawn_cap_install_t *install =
			&request->cap_installs[transaction->cap_index];
		error = ops->cap_install_prepare(context, transaction->process_handle,
			transaction->thread_handle, install, &branch, &child_handle);
		if(branch != 0 && !ledger_add(transaction, SPAWN_RESOURCE_CAP_BRANCH,
				branch)) error = error != 0 ? error : -1;
		if(error != 0 || branch == 0 || child_handle == 0)
			return start_rollback(transaction, out_result, SPAWN_STAGE_BOOTSTRAP,
				error != 0 ? error : -1);
		transaction->result.installed_capabilities[transaction->cap_index] =
			child_handle;
		transaction->result.installed_capability_count++;
		transaction->state = install->bootstrap_tag != 0
			? SPAWN_TRANSACTION_CAP_PATCH : SPAWN_TRANSACTION_CAP_PREPARE;
		if(install->bootstrap_tag == 0) transaction->cap_index++;
		break;
	}
	case SPAWN_TRANSACTION_CAP_PATCH: {
		const spawn_cap_install_t *install =
			&request->cap_installs[transaction->cap_index];
		error = ops->bootstrap_patch(context, transaction->bootstrap_handle,
			install->bootstrap_tag,
			transaction->result.installed_capabilities[transaction->cap_index]);
		if(error != 0)
			return start_rollback(transaction, out_result, SPAWN_STAGE_BOOTSTRAP,
				error);
		transaction->cap_index++;
		transaction->state = SPAWN_TRANSACTION_CAP_PREPARE;
		break;
	}
	case SPAWN_TRANSACTION_BOOTSTRAP_FINALIZE:
		error = ops->bootstrap_finalize(context, transaction->process_handle,
			transaction->bootstrap_handle, request->bootstrap_address,
			request->bootstrap_size);
		if(error != 0)
			return start_rollback(transaction, out_result, SPAWN_STAGE_BOOTSTRAP,
				error);
		transaction->state = SPAWN_TRANSACTION_THREAD_START;
		break;
	case SPAWN_TRANSACTION_THREAD_START:
		error = ops->thread_start(context, transaction->thread_handle);
		if(error != 0)
			return start_rollback(transaction, out_result, SPAWN_STAGE_START, error);
		transaction->started = true;
		transaction->result.started = true;
		transaction->result.process_handle = transaction->process_handle;
		transaction->cleanup_cursor = transaction->ledger_count;
		if(transaction->prepare_start_pending) {
			transaction->prepare_start_abort = request->prepare_start_commit;
			transaction->state = SPAWN_TRANSACTION_PREPARE_COMMIT;
		} else transaction->state = SPAWN_TRANSACTION_LOCAL_CLEANUP;
		break;
	case SPAWN_TRANSACTION_PREPARE_COMMIT:
		error = transaction->prepare_start_abort(
			transaction->prepare_start_context);
		if(error == SPAWN_OPERATION_PENDING) break;
		if(error == 0) transaction->prepare_start_pending = false;
		else {
			transaction->result.failure_stage = SPAWN_STAGE_POST_START;
			transaction->result.operation_error = error;
			transaction->result.post_start_failure = true;
		}
		transaction->state = SPAWN_TRANSACTION_LOCAL_CLEANUP;
		break;
	case SPAWN_TRANSACTION_LOCAL_CLEANUP: {
		spawn_ledger_entry_t *entry = next_cleanup_entry(transaction);
		if(!entry) {
			if(transaction->result.operation_error != 0) {
				record_cleanup_debt(transaction, &transaction->result);
				return finish(transaction, out_result, SPAWN_POST_START_ERROR);
			}
			return finish(transaction, out_result, SPAWN_OK);
		}
		error = entry->type == SPAWN_RESOURCE_CAP_BRANCH
			? ops->cap_branch_commit(context, entry->handle)
			: ops->local_close(context, entry->type, entry->handle);
		if(error == 0) entry->occupied = false;
		else if(transaction->result.operation_error == 0) {
			transaction->result.failure_stage = SPAWN_STAGE_POST_START;
			transaction->result.operation_error = error;
			transaction->result.post_start_failure = true;
		}
		break;
	}
	case SPAWN_TRANSACTION_ROLLBACK_PREPARE_ABORT:
		if(transaction->prepare_start_pending) {
			error = transaction->prepare_start_abort(
				transaction->prepare_start_context);
			if(error == SPAWN_OPERATION_PENDING) break;
			if(error == 0) transaction->prepare_start_pending = false;
			else if(transaction->result.rollback_error == 0)
				transaction->result.rollback_error = error;
		}
		transaction->state = SPAWN_TRANSACTION_ROLLBACK_LOCAL_CLEANUP;
		break;
	case SPAWN_TRANSACTION_ROLLBACK_LOCAL_CLEANUP: {
		spawn_ledger_entry_t *entry = next_cleanup_entry(transaction);
		if(!entry) {
			transaction->state = SPAWN_TRANSACTION_ROLLBACK_TERMINATE;
			return publish(transaction, out_result, SPAWN_IN_PROGRESS);
		}
		error = entry->type == SPAWN_RESOURCE_CAP_BRANCH
			? ops->cap_branch_rollback(context, entry->handle,
				&entry->rollback_revoke_complete)
			: ops->local_close(context, entry->type, entry->handle);
		if(error == 0) entry->occupied = false;
		else if(transaction->result.rollback_error == 0)
			transaction->result.rollback_error = error;
		break;
	}
	case SPAWN_TRANSACTION_ROLLBACK_TERMINATE:
		if(!transaction->process_created) {
			return finish(transaction, out_result,
				transaction->result.rollback_error == 0
					? SPAWN_BACKEND_ERROR : SPAWN_ROLLBACK_ERROR);
		}
		error = ops->process_terminate(context, transaction->process_handle);
		if(error != 0) {
			if(transaction->result.rollback_error == 0)
				transaction->result.rollback_error = error;
			return finish(transaction, out_result, SPAWN_ROLLBACK_ERROR);
		}
		transaction->terminate_accepted = true;
		transaction->state = SPAWN_TRANSACTION_ROLLBACK_WAIT;
		break;
	case SPAWN_TRANSACTION_ROLLBACK_WAIT:
		error = ops->process_wait(context, transaction->process_handle);
		if(error == SPAWN_OPERATION_PENDING) break;
		if(error != 0) {
			if(transaction->result.rollback_error == 0)
				transaction->result.rollback_error = error;
			return finish(transaction, out_result, SPAWN_ROLLBACK_ERROR);
		}
		transaction->process_waited = true;
		transaction->state = SPAWN_TRANSACTION_ROLLBACK_PROCESS_CLOSE;
		break;
	case SPAWN_TRANSACTION_ROLLBACK_PROCESS_CLOSE:
		error = cleanup_process(transaction, ops, context);
		if(error != 0 && transaction->result.rollback_error == 0)
			transaction->result.rollback_error = error;
		return finish(transaction, out_result,
			transaction->result.rollback_error == 0
				? SPAWN_BACKEND_ERROR : SPAWN_ROLLBACK_ERROR);
	default:
		return SPAWN_BAD_STATE;
	}
	return publish(transaction, out_result, SPAWN_IN_PROGRESS);
}

spawn_status_t spawn_transaction_cleanup_local(
		spawn_transaction_t *transaction, const spawn_ops_t *ops,
		void *ops_context) {
	if(!transaction || !valid_ops(ops)) return SPAWN_INVALID_ARGUMENT;
	int error;
	if(transaction->started) {
		error = 0;
		if(transaction->prepare_start_pending) {
			int prepare_error = transaction->prepare_start_abort(
				transaction->prepare_start_context);
			if(prepare_error == 0) transaction->prepare_start_pending = false;
			else error = prepare_error;
		}
		int local_error = cleanup_local(transaction, ops, ops_context, true);
		if(error == 0) error = local_error;
	} else error = rollback_before_start(transaction, ops, ops_context);
	return error == 0
		? SPAWN_OK : transaction->started ? SPAWN_POST_START_ERROR
		: SPAWN_ROLLBACK_ERROR;
}

spawn_status_t spawn_transaction_run(spawn_transaction_t *transaction,
		const spawn_request_t *request, const spawn_ops_t *ops,
		void *ops_context, spawn_result_t *out_result) {
	if(!out_result) return SPAWN_INVALID_ARGUMENT;
	spawn_status_t status = spawn_transaction_begin(transaction, request, ops,
		ops_context);
	if(status != SPAWN_IN_PROGRESS) return status;
	do status = spawn_transaction_step(transaction, out_result);
	while(status == SPAWN_IN_PROGRESS);
	return status;
}

void spawn_result_mark_post_start_failure(spawn_result_t *result, int error) {
	if(!result || !result->started) return;
	result->failure_stage = SPAWN_STAGE_POST_START;
	result->operation_error = error;
	result->post_start_failure = true;
}

int spawn_result_close_process(spawn_result_t *result,
		const spawn_ops_t *ops, void *ops_context) {
	if(!result || !ops || !ops->local_close || result->process_handle == 0)
		return -1;
	int error = ops->local_close(ops_context, SPAWN_RESOURCE_PROCESS,
		result->process_handle);
	if(error == 0) result->process_handle = 0;
	return error;
}
