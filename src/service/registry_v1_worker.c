#include <service/registry_v1.h>

#include "registry_v1_internal.h"

static void watch_remove(registry_v1_watch_t *watch) {
	if(watch) bytes_zero(watch, sizeof(*watch));
}

int registry_v1_worker_drain_watch(registry_v1_t *registry,
		uint64_t watch_identity, const registry_v1_worker_backend_t *backend,
		void *backend_context, uint32_t budget, uint32_t *out_sent) {
	if(out_sent) *out_sent = 0;
	if(!registry || !backend || !backend->endpoint_send || budget == 0)
		return REGISTRY_V1_WORKER_FAILED;
	if(!registry_enter(registry)) return REGISTRY_V1_WORKER_FAILED;
	registry_v1_watch_t *watch = watch_find(registry, watch_identity);
	if(!watch) return REGISTRY_V1_WORKER_CLOSED;
	uint32_t sent = 0;
	while(sent < budget) {
		registry_v1_event_t event;
		bool transport_overflow = watch->transport_overflow_pending;
		if(transport_overflow) {
			event = (registry_v1_event_t) {
				.type = REGISTRY_V1_EVENT_OVERFLOW,
				.sequence = watch->transport_overflow_sequence,
			};
		} else if(watch->count != 0) {
			event = watch->queue[watch->head];
		} else if(watch->overflow_pending) {
			event = (registry_v1_event_t) {
				.type = REGISTRY_V1_EVENT_OVERFLOW,
				.sequence = watch->overflow_from_sequence,
			};
		} else {
			break;
		}
		uint8_t wire[REGISTRY_V1_INLINE_MAX];
		uint32_t wire_size;
		if(registry_v1_serialize_watch_event(&event, 0, wire, &wire_size)
				!= REGISTRY_V1_OK) return REGISTRY_V1_WORKER_FAILED;
		int result = backend->endpoint_send(backend_context,
			watch->event_endpoint, wire, wire_size);
		if(result == REGISTRY_V1_WORKER_AGAIN) {
			if(!watch->transport_overflow_pending) {
				watch->transport_overflow_pending = true;
				watch->transport_overflow_sequence = event.sequence;
			}
			if(out_sent) *out_sent = sent;
			return REGISTRY_V1_WORKER_AGAIN;
		}
		if(result == REGISTRY_V1_WORKER_CLOSED) {
			watch_remove(watch);
			if(out_sent) *out_sent = sent;
			return REGISTRY_V1_WORKER_CLOSED;
		}
		if(result != REGISTRY_V1_WORKER_OK) {
			if(out_sent) *out_sent = sent;
			return REGISTRY_V1_WORKER_FAILED;
		}
		if(transport_overflow) {
			watch->transport_overflow_pending = false;
			watch->transport_overflow_sequence = 0;
			watch->overflow_pending = false;
			watch->overflow_from_sequence = 0;
		} else if(watch->count != 0) {
			watch->head = (uint8_t)((watch->head + 1)
				% REGISTRY_V1_WATCH_QUEUE_DEPTH);
			watch->count--;
		} else {
			watch->overflow_pending = false;
			watch->overflow_from_sequence = 0;
		}
		sent++;
	}
	if(out_sent) *out_sent = sent;
	return REGISTRY_V1_WORKER_OK;
}

registry_v1_status_t registry_v1_worker_connect(registry_v1_t *registry,
		registry_v1_connect_tx_t *transaction,
		const registry_v1_worker_backend_t *backend, void *backend_context,
		uint64_t *out_client_handle, uint64_t *out_generation) {
	if(out_client_handle) *out_client_handle = 0;
	if(out_generation) *out_generation = 0;
	if(!registry || !transaction || !transaction->active || !backend
			|| !backend->capability_derive || !backend->capability_close
			|| transaction->actual_rights == 0) {
		if(registry && transaction) registry_v1_connect_abort(registry,
			transaction);
		return REGISTRY_V1_INVALID_ARGUMENT;
	}
	registry_v1_enrollment_t *client = enrollment_find(registry,
		transaction->client_identity);
	if(!client) {
		registry_v1_connect_abort(registry, transaction);
		return REGISTRY_V1_NOT_AUTHORIZED;
	}
	uint64_t installed_handle = 0;
	if(backend->capability_derive(backend_context, transaction->listener,
			client->install_capability, transaction->actual_rights,
			transaction->actual_flags, &installed_handle) != 0
			|| installed_handle == 0) {
		if(installed_handle) (void)backend->capability_close(backend_context,
			client->install_capability, installed_handle);
		registry_v1_connect_abort(registry, transaction);
		return REGISTRY_V1_RESOURCE_EXHAUSTED;
	}
	uint64_t generation = 0;
	registry_v1_status_t status = registry_v1_connect_commit(registry,
		transaction, installed_handle, out_client_handle, &generation);
	if(status != REGISTRY_V1_OK) {
		(void)backend->capability_close(backend_context,
			client->install_capability, installed_handle);
		return status;
	}
	if(out_generation) *out_generation = generation;
	return REGISTRY_V1_OK;
}

static registry_v1_status_t snapshot_wire_serialize(
		const registry_v1_rescan_page_t *page,
		uint8_t wire_buffer[REGISTRY_V1_RESULT_WIRE_MAX], uint32_t *out_size) {
	if(!page || !wire_buffer || !out_size
			|| page->count > REGISTRY_V1_RESCAN_PAGE)
		return REGISTRY_V1_INVALID_ARGUMENT;
	uint32_t records_bytes = page->count * REGISTRY_V1_SNAPSHOT_RECORD_STRIDE;
	uint32_t total = records_bytes;
	for(uint32_t i = 0; i < page->count; i++) {
		uint32_t properties_bytes = page->records[i].property_count
			* sizeof(registry_v1_property_record_t);
		if(page->records[i].property_count > REGISTRY_V1_PROPERTY_MAX
				|| total > REGISTRY_V1_RESULT_WIRE_MAX - properties_bytes)
			return REGISTRY_V1_RESOURCE_EXHAUSTED;
		total += properties_bytes;
	}
	bytes_zero(wire_buffer, total);
	uint32_t property_offset = records_bytes;
	for(uint32_t i = 0; i < page->count; i++) {
		const registry_v1_snapshot_record_t *source = &page->records[i];
		if(!key_valid(&source->key)
				|| !properties_valid(source->properties, source->property_count)
				|| source->major == 0) return REGISTRY_V1_INTERNAL_ERROR;
		uint8_t *record = wire_buffer + i * REGISTRY_V1_SNAPSHOT_RECORD_STRIDE;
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
			* sizeof(registry_v1_property_record_t);
	}
	*out_size = total;
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_worker_rescan(registry_v1_t *registry,
		uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
		uint64_t cursor, uint64_t expected_epoch,
		const registry_v1_worker_backend_t *backend, void *backend_context,
		uint8_t wire_buffer[REGISTRY_V1_RESULT_WIRE_MAX],
		registry_v1_worker_rescan_result_t *out_result) {
	if(out_result) bytes_zero(out_result, sizeof(*out_result));
	if(!registry || !backend || !backend->capability_close
			|| !backend->result_slice_create || !backend->result_slice_seal
			|| !backend->result_slice_install || !wire_buffer || !out_result)
		return REGISTRY_V1_INVALID_ARGUMENT;
	registry_v1_enrollment_t *client = enrollment_find(registry, client_identity);
	if(!client) return REGISTRY_V1_NOT_AUTHORIZED;
	registry_v1_rescan_tx_t transaction;
	registry_v1_rescan_page_t page;
	registry_v1_status_t status = registry_v1_rescan_prepare(registry, now_ns,
		client_identity, watch_identity, cursor, expected_epoch, &transaction,
		&page);
	if(status != REGISTRY_V1_OK) return status;
	uint32_t wire_size = 0;
	status = snapshot_wire_serialize(&page, wire_buffer, &wire_size);
	uint64_t source_handle = 0;
	uint64_t client_handle = 0;
	if(status == REGISTRY_V1_OK && page.count != 0
			&& (backend->result_slice_create(backend_context, wire_buffer,
				wire_size, &source_handle) != 0 || source_handle == 0))
		status = REGISTRY_V1_RESOURCE_EXHAUSTED;
	if(status == REGISTRY_V1_OK && source_handle
			&& backend->result_slice_seal(backend_context, source_handle) != 0)
		status = REGISTRY_V1_INTERNAL_ERROR;
	if(status == REGISTRY_V1_OK && source_handle
			&& (backend->result_slice_install(backend_context, source_handle,
				client->install_capability, &client_handle) != 0
				|| client_handle == 0))
		status = REGISTRY_V1_RESOURCE_EXHAUSTED;
	if(status == REGISTRY_V1_OK)
		status = registry_v1_rescan_commit(registry, &transaction);
	else
		registry_v1_rescan_abort(registry, &transaction);
	if(source_handle) (void)backend->capability_close(backend_context, 0,
		source_handle);
	if(status != REGISTRY_V1_OK && client_handle)
		(void)backend->capability_close(backend_context,
			client->install_capability, client_handle);
	if(status != REGISTRY_V1_OK) return status;
	out_result->client_handle = client_handle;
	out_result->snapshot_sequence = page.snapshot_sequence;
	out_result->next_cursor = page.next_cursor;
	out_result->epoch = page.epoch;
	out_result->record_count = page.count;
	out_result->wire_size = wire_size;
	return REGISTRY_V1_OK;
}
