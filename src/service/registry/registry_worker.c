#include <service/experimental/registry_worker.h>
#include <service/experimental/registry_wire_codec.h>

#include "registry_internal.h"

static uint16_t wire_event_type(registry_event_type_t type) {
	switch(type) {
	case REGISTRY_EVENT_ADDED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_ADDED;
	case REGISTRY_EVENT_REMOVED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_REMOVED;
	case REGISTRY_EVENT_OVERFLOW: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_OVERFLOW;
	default: return 0;
	}
}

int registry_worker_drain_watch(registry_t *registry,
		uint64_t watch_identity, const registry_worker_backend_t *backend,
		void *backend_context, uint32_t budget, uint32_t *out_sent) {
	if(out_sent) *out_sent = 0;
	if(!registry || !backend || !backend->endpoint_send || budget == 0)
		return REGISTRY_WORKER_FAILED;
	if(!registry_enter(registry)) return REGISTRY_WORKER_FAILED;
	registry_watch_t *watch = watch_find(registry, watch_identity);
	if(!watch) return REGISTRY_WORKER_CLOSED;
	uint32_t sent = 0;
	while(sent < budget) {
		registry_event_t event;
		bool transport_overflow = watch->transport_overflow_pending;
		if(transport_overflow) {
			event = (registry_event_t) {
				.type = REGISTRY_EVENT_OVERFLOW,
				.sequence = watch->transport_overflow_sequence,
			};
		} else if(watch->count != 0) {
			event = watch->queue[watch->head];
		} else if(watch->overflow_pending) {
			event = (registry_event_t) {
				.type = REGISTRY_EVENT_OVERFLOW,
				.sequence = watch->overflow_from_sequence,
			};
		} else {
			break;
		}
		zero_experimental_registry_wire_v1_event_t wire_event = {
			.name_length = event.key.name_length,
			.generation = event.generation,
			.sequence = event.sequence,
			.type = wire_event_type((registry_event_type_t)event.type),
			.remove_reason = event.remove_reason,
			.major = event.major,
			.minor = event.minor,
		};
		bytes_copy(wire_event.interface_id, event.key.interface_id, 16);
		bytes_copy(wire_event.name, event.key.name, event.key.name_length);
		uint8_t wire[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX];
		uint32_t wire_size;
		if(zero_experimental_registry_wire_v1_serialize_watch_event(&wire_event, 0,
				wire, &wire_size) != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK)
			return REGISTRY_WORKER_FAILED;
		int result = backend->endpoint_send(backend_context,
			watch->event_endpoint, wire, wire_size);
		if(result == REGISTRY_WORKER_AGAIN) {
			if(!watch->transport_overflow_pending) {
				watch->transport_overflow_pending = true;
				watch->transport_overflow_sequence = event.sequence;
			}
			if(out_sent) *out_sent = sent;
			return REGISTRY_WORKER_AGAIN;
		}
		if(result == REGISTRY_WORKER_CLOSED) {
			if(out_sent) *out_sent = sent;
			return REGISTRY_WORKER_CLOSED;
		}
		if(result != REGISTRY_WORKER_OK) {
			if(out_sent) *out_sent = sent;
			return REGISTRY_WORKER_FAILED;
		}
		if(transport_overflow) {
			watch->transport_overflow_pending = false;
			watch->transport_overflow_sequence = 0;
			watch->overflow_pending = false;
			watch->overflow_from_sequence = 0;
		} else if(watch->count != 0) {
			watch->head = (uint8_t)((watch->head + 1)
				% REGISTRY_WATCH_QUEUE_DEPTH);
			watch->count--;
		} else {
			watch->overflow_pending = false;
			watch->overflow_from_sequence = 0;
		}
		sent++;
	}
	if(out_sent) *out_sent = sent;
	return REGISTRY_WORKER_OK;
}

registry_status_t registry_worker_connect(registry_t *registry,
		registry_connect_tx_t *transaction,
		const registry_worker_backend_t *backend, void *backend_context,
		uint64_t *out_client_handle, uint64_t *out_generation) {
	if(out_client_handle) *out_client_handle = 0;
	if(out_generation) *out_generation = 0;
	if(transaction && transaction->cleanup_pending && backend) {
		if((transaction->cleanup_rollback
				&& !backend->capability_branch_rollback)
				|| (!transaction->cleanup_rollback
					&& !backend->capability_branch_commit))
			return transaction->cleanup_status;
		int cleanup = transaction->cleanup_rollback
			? backend->capability_branch_rollback(backend_context,
				transaction->cleanup_branch)
			: backend->capability_branch_commit(backend_context,
				transaction->cleanup_branch);
		if(cleanup != 0) return transaction->cleanup_status;
		transaction->cleanup_pending = false;
		transaction->cleanup_branch = 0;
		if(transaction->cleanup_rollback)
			registry_connect_abort(registry, transaction);
		return transaction->cleanup_status;
	}
	if(!registry || !transaction || !transaction->active || !backend
			|| !backend->capability_branch_prepare
			|| !backend->capability_branch_commit
			|| !backend->capability_branch_rollback
			|| transaction->actual_rights == 0) {
		if(registry && transaction) registry_connect_abort(registry,
			transaction);
		return REGISTRY_INVALID_ARGUMENT;
	}
	registry_enrollment_t *client = enrollment_find(registry,
		transaction->client_identity);
	if(!client) {
		registry_connect_abort(registry, transaction);
		return REGISTRY_NOT_AUTHORIZED;
	}
	uint64_t installed_handle = 0;
	uint64_t branch = 0;
	int derive_result = backend->capability_branch_prepare(backend_context,
		transaction->listener, client->install_capability,
		transaction->actual_rights, transaction->actual_flags, &branch,
		&installed_handle);
	if(derive_result != 0
			|| branch == 0
			|| installed_handle == 0) {
		if(branch && backend->capability_branch_rollback) {
			if(backend->capability_branch_rollback(backend_context, branch) != 0) {
				transaction->cleanup_branch = branch;
				transaction->cleanup_status = REGISTRY_RESOURCE_EXHAUSTED;
				transaction->cleanup_rollback = true;
				transaction->cleanup_pending = true;
				return REGISTRY_RESOURCE_EXHAUSTED;
			}
		}
		registry_connect_abort(registry, transaction);
		return REGISTRY_RESOURCE_EXHAUSTED;
	}
	uint64_t generation = 0;
	registry_status_t status = registry_connect_commit(registry,
		transaction, installed_handle, out_client_handle, &generation);
	if(status != REGISTRY_OK) {
		if(branch && backend->capability_branch_rollback) {
			if(backend->capability_branch_rollback(backend_context, branch) != 0) {
				transaction->cleanup_branch = branch;
				transaction->cleanup_status = status;
				transaction->cleanup_rollback = true;
				transaction->cleanup_pending = true;
				return status;
			}
		}
		else if(backend->capability_close)
			(void)backend->capability_close(backend_context,
				client->install_capability, installed_handle);
		return status;
	}
	if(branch && (!backend->capability_branch_commit
			|| backend->capability_branch_commit(backend_context, branch) != 0)) {
		transaction->cleanup_branch = branch;
		transaction->cleanup_status = REGISTRY_OK;
		transaction->cleanup_rollback = false;
		transaction->cleanup_pending = true;
	}
	if(out_generation) *out_generation = generation;
	return REGISTRY_OK;
}

static registry_status_t snapshot_wire_serialize(
		const registry_rescan_page_t *page,
		uint8_t wire_buffer[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX], uint32_t *out_size) {
	if(!page || !wire_buffer || !out_size
			|| page->count > REGISTRY_RESCAN_PAGE)
		return REGISTRY_INVALID_ARGUMENT;
	uint32_t records_bytes = page->count * ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE;
	uint32_t total = records_bytes;
	for(uint32_t i = 0; i < page->count; i++) {
		uint32_t properties_bytes = page->records[i].property_count
			* sizeof(zero_experimental_registry_wire_v1_property_record_t);
		if(page->records[i].property_count > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX
				|| total > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX - properties_bytes)
			return REGISTRY_RESOURCE_EXHAUSTED;
		total += properties_bytes;
	}
	bytes_zero(wire_buffer, total);
	uint32_t property_offset = records_bytes;
	for(uint32_t i = 0; i < page->count; i++) {
		const registry_snapshot_record_t *source = &page->records[i];
		if(!key_valid(&source->key)
				|| !properties_valid(source->properties, source->property_count)
				|| source->major == 0) return REGISTRY_INTERNAL_ERROR;
		uint8_t *record = wire_buffer + i * ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE;
		record[0] = source->key.name_length;
		record[1] = source->property_count;
		write_u16(record + 2, source->major);
		write_u16(record + 4, source->minor);
		write_u16(record + 6, 1);
		bytes_copy(record + 8, source->key.interface_id, 16);
		bytes_copy(record + 24, source->key.name, source->key.name_length);
		write_u64(record + 120, source->generation);
		write_u64(record + 128, source->provider_nonce);
		write_u64(record + 136, source->sequence);
		write_u32(record + 144, source->property_count);
		if(source->property_count) write_u32(record + 148, property_offset);
		write_u64(record + 152, source->epoch);
		serialize_properties(wire_buffer, property_offset, source->properties,
			source->property_count);
		property_offset += source->property_count
			* sizeof(zero_experimental_registry_wire_v1_property_record_t);
	}
	*out_size = total;
	return REGISTRY_OK;
}

registry_status_t registry_worker_rescan_prepare(registry_t *registry,
		uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
		uint64_t cursor, uint64_t expected_epoch,
		const registry_worker_backend_t *backend, void *backend_context,
		uint8_t wire_buffer[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX],
		registry_worker_rescan_tx_t *transaction,
		registry_worker_rescan_result_t *out_result) {
	if(out_result) bytes_zero(out_result, sizeof(*out_result));
	if(transaction) bytes_zero(transaction, sizeof(*transaction));
	if(!registry || !backend
			|| !backend->result_slice_create || !backend->result_slice_seal
			|| !backend->capability_close
			|| !backend->result_slice_install_prepare
			|| !backend->capability_branch_commit
			|| !backend->capability_branch_rollback
			|| !wire_buffer || !transaction || !out_result)
		return REGISTRY_INVALID_ARGUMENT;
	registry_enrollment_t *client = enrollment_find(registry, client_identity);
	if(!client) return REGISTRY_NOT_AUTHORIZED;
	registry_rescan_page_t page;
	registry_status_t status = registry_rescan_prepare(registry, now_ns,
		client_identity, watch_identity, cursor, expected_epoch,
		&transaction->cursor,
		&page);
	if(status != REGISTRY_OK) return status;
	uint32_t wire_size = 0;
	status = snapshot_wire_serialize(&page, wire_buffer, &wire_size);
	uint64_t source_handle = 0;
	uint64_t client_handle = 0;
	if(status == REGISTRY_OK && page.count != 0
			&& (backend->result_slice_create(backend_context, wire_buffer,
				wire_size, &source_handle) != 0 || source_handle == 0))
		status = REGISTRY_RESOURCE_EXHAUSTED;
	if(status == REGISTRY_OK && source_handle
			&& backend->result_slice_seal(backend_context, source_handle) != 0)
		status = REGISTRY_INTERNAL_ERROR;
	if(status == REGISTRY_OK && source_handle
			&& (backend->result_slice_install_prepare(backend_context, source_handle,
				client->install_capability, &transaction->capability_branch,
				&client_handle) != 0
				|| transaction->capability_branch == 0
				|| client_handle == 0))
		status = REGISTRY_RESOURCE_EXHAUSTED;
	if(source_handle && backend->capability_close(backend_context, 0,
			source_handle) != 0) {
		transaction->source_handle = source_handle;
		if(status == REGISTRY_OK) status = REGISTRY_INTERNAL_ERROR;
	}
	if(status != REGISTRY_OK) {
		if(transaction->capability_branch) {
			if(!backend->capability_branch_rollback
					|| backend->capability_branch_rollback(backend_context,
						transaction->capability_branch) != 0) {
				transaction->cleanup_status = status;
				transaction->rollback_pending = true;
				transaction->active = true;
				return status;
			}
			transaction->capability_branch = 0;
		}
		else if(client_handle && backend->capability_close)
			(void)backend->capability_close(backend_context,
				client->install_capability, client_handle);
		registry_rescan_abort(registry, &transaction->cursor);
		if(transaction->source_handle) {
			transaction->cleanup_status = status;
			transaction->rollback_pending = true;
			transaction->active = true;
			return status;
		}
	}
	if(status != REGISTRY_OK) return status;
	transaction->active = true;
	out_result->client_handle = client_handle;
	out_result->snapshot_sequence = page.snapshot_sequence;
	out_result->next_cursor = page.next_cursor;
	out_result->epoch = page.epoch;
	out_result->record_count = page.count;
	out_result->wire_size = wire_size;
	return REGISTRY_OK;
}

registry_status_t registry_worker_rescan_commit(registry_t *registry,
		const registry_worker_backend_t *backend, void *backend_context,
		registry_worker_rescan_tx_t *transaction) {
	if(!registry || !backend || !transaction || !transaction->active)
		return REGISTRY_INVALID_ARGUMENT;
	if(transaction->rollback_pending) {
		if(transaction->source_handle) {
			if(!backend->capability_close
					|| backend->capability_close(backend_context, 0,
						transaction->source_handle) != 0)
				return transaction->cleanup_status;
			transaction->source_handle = 0;
		}
		if(transaction->capability_branch) {
			if(!backend->capability_branch_rollback
					|| backend->capability_branch_rollback(backend_context,
						transaction->capability_branch) != 0)
				return transaction->cleanup_status;
			transaction->capability_branch = 0;
		}
		transaction->rollback_pending = false;
		transaction->active = false;
		return transaction->cleanup_status;
	}
	if(transaction->cursor_committed) {
		if(transaction->capability_branch && !backend->capability_branch_commit)
			return REGISTRY_INVALID_ARGUMENT;
		if(transaction->capability_branch
				&& backend->capability_branch_commit(backend_context,
					transaction->capability_branch) != 0)
			return REGISTRY_OK;
		transaction->capability_branch = 0;
		transaction->active = false;
		return REGISTRY_OK;
	}
	registry_status_t status = registry_rescan_commit(registry,
		&transaction->cursor);
	if(status != REGISTRY_OK && transaction->capability_branch
			&& backend->capability_branch_rollback) {
		if(backend->capability_branch_rollback(backend_context,
				transaction->capability_branch) != 0) {
			transaction->cleanup_status = status;
			transaction->rollback_pending = true;
			return status;
		}
	}
	else if(status == REGISTRY_OK && transaction->capability_branch
			&& (!backend->capability_branch_commit
				|| backend->capability_branch_commit(backend_context,
					transaction->capability_branch) != 0)) {
		transaction->cursor_committed = true;
		return REGISTRY_OK;
	}
	transaction->capability_branch = 0;
	transaction->active = false;
	return status;
}

void registry_worker_rescan_abort(registry_t *registry,
		const registry_worker_backend_t *backend, void *backend_context,
		registry_worker_rescan_tx_t *transaction) {
	if(!transaction || !transaction->active) return;
	if(transaction->cursor_committed) return;
	if(transaction->source_handle) {
		if(!backend || !backend->capability_close
				|| backend->capability_close(backend_context, 0,
					transaction->source_handle) != 0) {
			transaction->rollback_pending = true;
			return;
		}
		transaction->source_handle = 0;
	}
	if(transaction->capability_branch && backend
			&& backend->capability_branch_rollback
			&& backend->capability_branch_rollback(backend_context,
				transaction->capability_branch) != 0) {
		transaction->rollback_pending = true;
		return;
	}
	if(transaction->capability_branch
			&& (!backend || !backend->capability_branch_rollback)) {
		transaction->rollback_pending = true;
		return;
	}
	transaction->capability_branch = 0;
	transaction->rollback_pending = false;
	registry_rescan_abort(registry, &transaction->cursor);
	transaction->active = false;
}
