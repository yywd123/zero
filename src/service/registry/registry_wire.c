#include <service/experimental/registry.h>
#include <service/experimental/registry_wire_codec.h>

#include "registry_internal.h"

static zero_experimental_registry_wire_v1_status_t wire_status(
		registry_status_t status) {
	switch(status) {
	case REGISTRY_OK: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
	case REGISTRY_INVALID_ARGUMENT: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	case REGISTRY_NOT_AUTHORIZED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_AUTHORIZED;
	case REGISTRY_NOT_FOUND: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_FOUND;
	case REGISTRY_ALREADY_EXISTS: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_ALREADY_EXISTS;
	case REGISTRY_NOT_SUPPORTED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_SUPPORTED;
	case REGISTRY_RESOURCE_EXHAUSTED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	case REGISTRY_STALE_GENERATION: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_STALE_GENERATION;
	case REGISTRY_PROVIDER_DEAD: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROVIDER_DEAD;
	case REGISTRY_OVERFLOW_REQUIRED: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OVERFLOW_REQUIRED;
	case REGISTRY_INTERNAL_ERROR: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	default: return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	}
}

static zero_experimental_registry_wire_v1_status_t descriptor_validate(const void *snapshot,
		size_t snapshot_size, size_t fixed_size, const uint8_t **out_bytes) {
	if(!snapshot || !out_bytes || ((uintptr_t)snapshot & 7)
			|| snapshot_size < fixed_size
			|| snapshot_size > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_MAX)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	const uint8_t *bytes = snapshot;
	if(read_u32(bytes) != snapshot_size
			|| read_u16(bytes + 4) != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION
			|| read_u16(bytes + 6) != 0 || read_u64(bytes + 8) != 0)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	*out_bytes = bytes;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

static zero_experimental_registry_wire_v1_status_t parse_key(const uint8_t *name,
		uint8_t name_length, const uint8_t interface_id[16],
		registry_key_t *out_key) {
	if(!out_key || name_length == 0 || name_length > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX
			|| !bytes_zeroed(name + name_length,
				ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX - name_length))
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	bytes_zero(out_key, sizeof(*out_key));
	out_key->name_length = name_length;
	bytes_copy(out_key->name, name, name_length);
	bytes_copy(out_key->interface_id, interface_id, 16);
	return key_valid(out_key) ? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK : ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
}

static zero_experimental_registry_wire_v1_status_t parse_properties(const uint8_t *bytes,
		size_t descriptor_size, size_t fixed_size, uint8_t count,
		uint32_t offset,
		registry_property_t out_properties[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX]) {
	if(count > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX || (count == 0) != (offset == 0))
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	if(count == 0) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
	size_t property_bytes = (size_t)count * sizeof(zero_experimental_registry_wire_v1_property_record_t);
	if((offset & 7) || offset < fixed_size || offset > descriptor_size
			|| property_bytes > descriptor_size - offset)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	for(uint8_t i = 0; i < count; i++) {
		const uint8_t *record = bytes + offset
			+ i * sizeof(zero_experimental_registry_wire_v1_property_record_t);
		uint8_t key_length = record[0];
		uint8_t value_length = record[1];
		if(key_length == 0 || key_length > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX
				|| value_length > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX
				|| read_u16(record + 2) != 0 || read_u32(record + 60) != 0
				|| !bytes_zeroed(record + 4 + key_length,
					ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX - key_length)
				|| !bytes_zeroed(record + 28 + value_length,
					ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX - value_length))
			return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
		registry_property_t *property = &out_properties[i];
		bytes_zero(property, sizeof(*property));
		property->key_length = key_length;
		property->value_length = value_length;
		bytes_copy(property->key, record + 4, key_length);
		bytes_copy(property->value, record + 28, value_length);
	}
	return properties_valid(out_properties, count)
		? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK : ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_parse_publish_descriptor(
		const void *snapshot, size_t snapshot_size, registry_key_t *out_key,
		uint16_t *out_major, uint16_t *out_minor,
		registry_property_t *out_properties,
		uint8_t *out_property_count, uint64_t *out_provider_nonce,
		uint64_t *out_expected_generation, uint32_t *out_listener_queue_depth,
		uint32_t *out_maximum_inline_bytes,
		uint32_t *out_maximum_queued_inline_bytes) {
	if(!out_key || !out_major || !out_minor || !out_properties
			|| !out_property_count || !out_provider_nonce
			|| !out_expected_generation || !out_listener_queue_depth
			|| !out_maximum_inline_bytes || !out_maximum_queued_inline_bytes)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	const uint8_t *bytes;
	zero_experimental_registry_wire_v1_status_t status = descriptor_validate(snapshot, snapshot_size,
		192, &bytes);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	uint8_t property_count = bytes[17];
	if(read_u16(bytes + 18) == 0 || read_u16(bytes + 22) != 0
			|| read_u32(bytes + 136) == 0 || read_u32(bytes + 136) > 64
			|| read_u32(bytes + 140) == 0 || read_u32(bytes + 140) > 256
			|| read_u32(bytes + 144) == 0 || read_u32(bytes + 144) > 16384
			|| read_u32(bytes + 148) != 0 || read_u64(bytes + 152) == 0
			|| read_u32(bytes + 172) != 0
			|| !bytes_zeroed(bytes + 176, 16))
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	status = parse_key(bytes + 40, bytes[16], bytes + 24, out_key);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	status = parse_properties(bytes, snapshot_size, 192, property_count,
		read_u32(bytes + 168), out_properties);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	*out_major = read_u16(bytes + 18);
	*out_minor = read_u16(bytes + 20);
	*out_property_count = property_count;
	*out_provider_nonce = read_u64(bytes + 152);
	*out_expected_generation = read_u64(bytes + 160);
	*out_listener_queue_depth = read_u32(bytes + 136);
	*out_maximum_inline_bytes = read_u32(bytes + 140);
	*out_maximum_queued_inline_bytes = read_u32(bytes + 144);
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

static void descriptor_header_write(uint8_t *bytes, uint32_t size) {
	write_u32(bytes, size);
	write_u16(bytes + 4, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION);
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_serialize_publish_descriptor(
		const registry_key_t *key, uint16_t major, uint16_t minor,
		const registry_property_t *properties, uint8_t property_count,
		uint32_t listener_queue_depth, uint32_t maximum_inline_bytes,
		uint32_t maximum_queued_inline_bytes, uint64_t provider_nonce,
		uint64_t expected_generation, void *out_descriptor, size_t out_capacity,
		size_t *out_size) {
	if(!key_valid(key) || major == 0 || !properties_valid(properties,
			property_count) || listener_queue_depth == 0
			|| listener_queue_depth > 64 || maximum_inline_bytes == 0
			|| maximum_inline_bytes > 256 || maximum_queued_inline_bytes == 0
			|| maximum_queued_inline_bytes > 16384 || provider_nonce == 0
			|| !out_descriptor || ((uintptr_t)out_descriptor & 7) || !out_size)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	size_t size = 192 + property_count * sizeof(zero_experimental_registry_wire_v1_property_record_t);
	if(out_capacity < size) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	uint8_t *bytes = out_descriptor;
	bytes_zero(bytes, size);
	descriptor_header_write(bytes, (uint32_t)size);
	bytes[16] = key->name_length;
	bytes[17] = property_count;
	write_u16(bytes + 18, major);
	write_u16(bytes + 20, minor);
	bytes_copy(bytes + 24, key->interface_id, 16);
	bytes_copy(bytes + 40, key->name, key->name_length);
	write_u32(bytes + 136, listener_queue_depth);
	write_u32(bytes + 140, maximum_inline_bytes);
	write_u32(bytes + 144, maximum_queued_inline_bytes);
	write_u64(bytes + 152, provider_nonce);
	write_u64(bytes + 160, expected_generation);
	if(property_count) {
		write_u32(bytes + 168, 192);
		serialize_properties(bytes, 192, properties, property_count);
	}
	*out_size = size;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_parse_connect_descriptor(
		const void *snapshot, size_t snapshot_size, registry_key_t *out_key,
		uint16_t *out_major, uint16_t *out_minimum_minor,
		registry_property_t *out_properties,
		uint8_t *out_property_count, uint64_t *out_minimum_generation) {
	if(!out_key || !out_major || !out_minimum_minor || !out_properties
			|| !out_property_count || !out_minimum_generation)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	const uint8_t *bytes;
	zero_experimental_registry_wire_v1_status_t status = descriptor_validate(snapshot, snapshot_size,
		192, &bytes);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	uint8_t property_count = bytes[17];
	if(read_u16(bytes + 18) == 0 || read_u16(bytes + 22) != 0
			|| read_u64(bytes + 136) == 0 || read_u32(bytes + 148) != 0
			|| read_u64(bytes + 160) != 0 || read_u32(bytes + 172) != 0
			|| !bytes_zeroed(bytes + 176, 16))
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	status = parse_key(bytes + 40, bytes[16], bytes + 24, out_key);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	status = parse_properties(bytes, snapshot_size, 192, property_count,
		read_u32(bytes + 168), out_properties);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	*out_major = read_u16(bytes + 18);
	*out_minimum_minor = read_u16(bytes + 20);
	*out_property_count = property_count;
	*out_minimum_generation = read_u64(bytes + 152);
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_serialize_connect_descriptor(
		const registry_key_t *key, uint16_t major, uint16_t minimum_minor,
		const registry_property_t *properties, uint8_t property_count,
		uint64_t requested_endpoint_rights, uint32_t requested_capability_flags,
		uint64_t minimum_generation, void *out_descriptor, size_t out_capacity,
		size_t *out_size) {
	if(!key_valid(key) || major == 0 || !properties_valid(properties,
			property_count) || requested_endpoint_rights == 0 || !out_descriptor
			|| ((uintptr_t)out_descriptor & 7) || !out_size)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	size_t size = 192 + property_count * sizeof(zero_experimental_registry_wire_v1_property_record_t);
	if(out_capacity < size) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	uint8_t *bytes = out_descriptor;
	bytes_zero(bytes, size);
	descriptor_header_write(bytes, (uint32_t)size);
	bytes[16] = key->name_length;
	bytes[17] = property_count;
	write_u16(bytes + 18, major);
	write_u16(bytes + 20, minimum_minor);
	bytes_copy(bytes + 24, key->interface_id, 16);
	bytes_copy(bytes + 40, key->name, key->name_length);
	write_u64(bytes + 136, requested_endpoint_rights);
	write_u32(bytes + 144, requested_capability_flags);
	write_u64(bytes + 152, minimum_generation);
	if(property_count) {
		write_u32(bytes + 168, 192);
		serialize_properties(bytes, 192, properties, property_count);
	}
	*out_size = size;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_parse_watch_descriptor(
		const void *snapshot, size_t snapshot_size, registry_key_t *out_filter,
		bool *out_interface_present, bool *out_include_existing) {
	if(!out_filter || !out_interface_present || !out_include_existing)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	const uint8_t *bytes;
	zero_experimental_registry_wire_v1_status_t status = descriptor_validate(snapshot, snapshot_size,
		160, &bytes);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	uint8_t prefix_length = bytes[16];
	uint8_t interface_present = bytes[17];
	uint32_t flags = read_u32(bytes + 132);
	if(prefix_length > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX || interface_present > 1
			|| read_u16(bytes + 18) != 0
			|| flags & ~ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_INCLUDE_EXISTING
			|| !bytes_zeroed(bytes + 136, 24)
			|| !bytes_zeroed(bytes + 36 + prefix_length,
				ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX - prefix_length)
			|| (!interface_present && !bytes_zeroed(bytes + 20, 16)))
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	bytes_zero(out_filter, sizeof(*out_filter));
	out_filter->name_length = prefix_length;
	bytes_copy(out_filter->name, bytes + 36, prefix_length);
	if(interface_present) {
		bytes_copy(out_filter->interface_id, bytes + 20, 16);
		if(bytes_zeroed(out_filter->interface_id, 16))
			return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	}
	if(!prefix_valid(out_filter, interface_present != 0))
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	*out_interface_present = interface_present != 0;
	*out_include_existing = flags & ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_INCLUDE_EXISTING;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_serialize_watch_descriptor(
		const registry_key_t *filter, bool interface_present,
		bool include_existing, void *out_descriptor, size_t out_capacity,
		size_t *out_size) {
	if(!prefix_valid(filter, interface_present) || !out_descriptor
			|| ((uintptr_t)out_descriptor & 7) || !out_size
			)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	if(out_capacity < 160) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	uint8_t *bytes = out_descriptor;
	bytes_zero(bytes, 160);
	descriptor_header_write(bytes, 160);
	bytes[16] = filter->name_length;
	bytes[17] = interface_present;
	if(interface_present) bytes_copy(bytes + 20, filter->interface_id, 16);
	bytes_copy(bytes + 36, filter->name, filter->name_length);
	if(include_existing) write_u32(bytes + 132,
		ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_INCLUDE_EXISTING);
	*out_size = 160;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_parse_rescan_descriptor(
		const void *snapshot, size_t snapshot_size, uint64_t *out_watch_identity,
		uint64_t *out_cursor, uint64_t *out_expected_epoch) {
	if(!out_watch_identity || !out_cursor || !out_expected_epoch)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	const uint8_t *bytes;
	zero_experimental_registry_wire_v1_status_t status = descriptor_validate(snapshot, snapshot_size,
		48, &bytes);
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) return status;
	if(read_u64(bytes + 16) == 0 || read_u64(bytes + 32) == 0
			|| read_u64(bytes + 40) != 0) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	*out_watch_identity = read_u64(bytes + 16);
	*out_cursor = read_u64(bytes + 24);
	*out_expected_epoch = read_u64(bytes + 32);
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_serialize_rescan_descriptor(
		uint64_t watch_identity, uint64_t cursor, uint64_t expected_epoch,
		void *out_descriptor, size_t out_capacity, size_t *out_size) {
	if(!watch_identity || !expected_epoch || !out_descriptor
			|| ((uintptr_t)out_descriptor & 7) || !out_size)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	if(out_capacity < 48) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	uint8_t *bytes = out_descriptor;
	bytes_zero(bytes, 48);
	descriptor_header_write(bytes, 48);
	write_u64(bytes + 16, watch_identity);
	write_u64(bytes + 24, cursor);
	write_u64(bytes + 32, expected_epoch);
	*out_size = 48;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

static void message_header_write(uint8_t *bytes, uint16_t opcode,
		uint32_t size, uint64_t request_id) {
	write_u32(bytes, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC);
	write_u16(bytes + 4, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION);
	write_u16(bytes + 6, opcode);
	write_u32(bytes + 8, size);
	write_u32(bytes + 12, 0);
	write_u64(bytes + 16, request_id);
	write_u64(bytes + 24, 0);
}

static void reply_begin(registry_dispatch_output_t *out, uint16_t opcode,
		uint32_t size, uint64_t request_id, zero_experimental_registry_wire_v1_status_t status) {
	bytes_zero(out, sizeof(*out));
	out->inline_size = size;
	out->status = status;
	out->opcode = opcode;
	message_header_write(out->inline_bytes, opcode, size, request_id);
	write_u32(out->inline_bytes + 32, status);
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_serialize_watch_event(
		const zero_experimental_registry_wire_v1_event_t *event,
		uint64_t request_id,
		uint8_t out_inline[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX], uint32_t *out_size) {
	if(!event || !out_inline || !out_size
			|| event->type < ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_ADDED
			|| event->type > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_OVERFLOW)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	bytes_zero(out_inline, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX);
	message_header_write(out_inline, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_EVENT, 176, request_id);
	write_u16(out_inline + 32, event->type);
	if(event->type == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_REMOVED)
		write_u16(out_inline + 34, event->remove_reason);
	if(event->type != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_OVERFLOW) {
		registry_key_t key = {
			.name_length = event->name_length,
		};
		bytes_copy(key.interface_id, event->interface_id, 16);
		bytes_copy(key.name, event->name, event->name_length);
		if(!key_valid(&key) || event->major == 0)
			return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
		out_inline[36] = key.name_length;
		write_u16(out_inline + 38, event->major);
		write_u16(out_inline + 40, event->minor);
		bytes_copy(out_inline + 44, key.interface_id, 16);
		bytes_copy(out_inline + 60, key.name, key.name_length);
		write_u64(out_inline + 160, event->generation);
	}
	write_u64(out_inline + 168, event->sequence);
	*out_size = 176;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

static zero_experimental_registry_wire_v1_status_t message_validate(const void *inline_message,
		size_t inline_size, zero_experimental_registry_wire_v1_message_header_t *out_header) {
	if(!inline_message || !out_header || inline_size < 32
			|| inline_size > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	const uint8_t *bytes = inline_message;
	out_header->magic = read_u32(bytes);
	out_header->version = read_u16(bytes + 4);
	out_header->opcode = read_u16(bytes + 6);
	out_header->size = read_u32(bytes + 8);
	out_header->flags = read_u32(bytes + 12);
	out_header->request_id = read_u64(bytes + 16);
	out_header->descriptor_handle = read_u64(bytes + 24);
	if(out_header->magic != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC
			|| out_header->version != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION
			|| out_header->size != inline_size || out_header->flags != 0)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_dispatch_prepare(registry_t *registry,
		uint64_t enrollment_identity, const void *inline_message,
		size_t inline_size, const void *descriptor_snapshot,
		size_t descriptor_size, const registry_dispatch_completion_t *completion,
		registry_dispatch_tx_t *transaction,
		registry_dispatch_output_t *out) {
	if(!registry || !transaction || !out) return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	transaction->previous_next_incarnation = registry->next_incarnation;
	zero_experimental_registry_wire_v1_message_header_t header;
	zero_experimental_registry_wire_v1_status_t status = message_validate(inline_message, inline_size,
		&header);
	uint64_t request_id = status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK ? header.request_id : 0;
	uint16_t reply_opcode = status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK
		? (header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH ? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH_REPLY
		: header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH ? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH_REPLY
		: header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT ? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT_REPLY
		: header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE ? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_REPLY
		: header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN ? ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN_REPLY : 0) : 0;
	if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
		reply_begin(out, reply_opcode, 40, request_id, status);
		return status;
	}
	if(!registry_enter(registry)) {
		reply_begin(out, reply_opcode, 40, request_id,
			ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR);
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR;
	}
	if(!enrollment_find(registry, enrollment_identity)) {
		reply_begin(out, reply_opcode, 40, request_id,
			ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_AUTHORIZED);
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_AUTHORIZED;
	}
	if(reply_opcode == 0) {
		reply_begin(out, header.opcode, 40, request_id,
			ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_SUPPORTED);
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_SUPPORTED;
	}
	bool needs_descriptor = header.opcode != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH;
	if((needs_descriptor && (header.descriptor_handle == 0
				|| !descriptor_snapshot || descriptor_size == 0))
			|| (!needs_descriptor && (header.descriptor_handle != 0
				|| descriptor_snapshot || descriptor_size != 0))) {
		reply_begin(out, reply_opcode, 40, request_id,
			ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT);
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	}
	out->close_descriptor = needs_descriptor;
	const registry_dispatch_completion_t empty_completion = {0};
	if(!completion) completion = &empty_completion;

	if(header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH) {
		registry_key_t key;
		registry_property_t properties[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX];
		uint8_t count;
		uint16_t major, minor;
		uint64_t nonce, expected;
		uint32_t queue_depth, maximum_inline, maximum_queued_inline;
		status = zero_experimental_registry_wire_v1_parse_publish_descriptor(descriptor_snapshot,
			descriptor_size, &key, &major, &minor, properties, &count, &nonce,
			&expected, &queue_depth, &maximum_inline, &maximum_queued_inline);
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK)
			status = wire_status(registry_publish_prepare_properties(registry,
				enrollment_identity, &key, major, minor, properties, count, nonce,
				expected, &transaction->publish));
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			transaction->listener = completion->publication_listener_source_handle;
			transaction->lease = completion->publication_lease_source_handle;
			if(!transaction->listener || !transaction->lease) {
				registry_publish_abort(registry, &transaction->publish);
				status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
			}
		}
		reply_begin(out, reply_opcode, 72, request_id, status);
		out->publication_cleanup.listener_source_handle = transaction->listener;
		out->publication_cleanup.lease_source_handle = transaction->lease;
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			write_u64(out->inline_bytes + 40, transaction->publish.generation);
			write_u64(out->inline_bytes + 48, registry->epoch);
			write_u64(out->inline_bytes + 56,
				completion->provider_listener_reply_handle);
			write_u64(out->inline_bytes + 64,
				completion->provider_lease_reply_handle);
		}
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			transaction->opcode = header.opcode;
			transaction->disposition = REGISTRY_DISPATCH_COMMIT_AFTER_REPLY;
			transaction->active = true;
		}
		(void)queue_depth;
		(void)maximum_inline;
		(void)maximum_queued_inline;
		out->close_descriptor = true;
		return status;
	}

	if(header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH) {
		registry_publication_cleanup_t cleanup = {0};
		if(inline_size != sizeof(zero_experimental_registry_wire_v1_unpublish_request_t))
			status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
		else {
			const uint8_t *bytes = inline_message;
			registry_key_t key;
			if(!bytes_zeroed(bytes + 33, 7)) status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
			else status = parse_key(bytes + 56, bytes[32], bytes + 40, &key);
			if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK)
				status = wire_status(registry_unpublish_prepare(registry,
					enrollment_identity, &key, read_u64(bytes + 152), 1,
					&transaction->unpublish, &cleanup));
		}
		reply_begin(out, reply_opcode, 40, request_id, status);
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			out->publication_cleanup = cleanup;
			transaction->opcode = header.opcode;
			transaction->disposition = REGISTRY_DISPATCH_COMMIT_AFTER_REPLY;
			transaction->active = true;
		}
		return status;
	}

	if(header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT) {
		registry_key_t key;
		registry_property_t properties[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX];
		uint8_t count;
		uint16_t major, minor;
		uint64_t minimum_generation;
		status = zero_experimental_registry_wire_v1_parse_connect_descriptor(descriptor_snapshot,
			descriptor_size, &key, &major, &minor, properties, &count,
			&minimum_generation);
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK)
			status = wire_status(registry_connect_prepare_properties(registry,
				enrollment_identity, &key, major, minor, properties, count,
				minimum_generation, &transaction->connect));
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			const uint8_t *connect_bytes = descriptor_snapshot;
			transaction->connect.actual_rights = read_u64(connect_bytes + 136);
			transaction->connect.actual_flags = read_u32(connect_bytes + 144);
		}
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			transaction->installed_client_handle =
				completion->client_endpoint_reply_handle;
			if(!transaction->installed_client_handle) {
				registry_connect_abort(registry, &transaction->connect);
				status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
			}
		}
		reply_begin(out, reply_opcode, 72, request_id, status);
		out->actual_major = transaction->connect.selected_major;
		out->actual_minor = transaction->connect.selected_minor;
		out->actual_endpoint_rights = transaction->connect.actual_rights;
		out->actual_capability_flags = transaction->connect.actual_flags;
		if(completion->installed_client_branch) {
			out->rollback_required = true;
			out->rollback_branch = completion->installed_client_branch;
		} else if(completion->client_endpoint_reply_handle) {
			out->rollback_required = true;
			out->rollback_handle = completion->client_endpoint_reply_handle;
		}
		if(status != ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			registry_connect_abort(registry, &transaction->connect);
		}
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			write_u64(out->inline_bytes + 40,
				transaction->installed_client_handle);
			write_u64(out->inline_bytes + 48, transaction->connect.generation);
			write_u64(out->inline_bytes + 56, registry->epoch);
			write_u16(out->inline_bytes + 64, transaction->connect.selected_major);
			write_u16(out->inline_bytes + 66, transaction->connect.selected_minor);
			transaction->disposition = REGISTRY_DISPATCH_COMMIT_AFTER_REPLY;
		} else {
			transaction->disposition = REGISTRY_DISPATCH_ROLLBACK;
		}
		transaction->opcode = header.opcode;
		transaction->active = true;
		out->close_descriptor = true;
		return status;
	}

	if(header.opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE) {
		registry_key_t filter;
		bool interface_present, include_existing;
		status = zero_experimental_registry_wire_v1_parse_watch_descriptor(descriptor_snapshot,
			descriptor_size, &filter, &interface_present, &include_existing);
		uint64_t watch_identity = 0;
		uint64_t watch_send = completion->watch_send_handle;
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK && !watch_send)
			status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK)
			status = wire_status(registry_watch_create_prepare(registry,
				enrollment_identity,
				&filter, interface_present, watch_send,
				include_existing, &transaction->watch, &watch_identity));
		reply_begin(out, reply_opcode, 72, request_id, status);
		if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
			write_u64(out->inline_bytes + 40, watch_identity);
			write_u64(out->inline_bytes + 48,
				completion->client_watch_receive_handle);
			write_u64(out->inline_bytes + 56, registry->sequence);
			write_u64(out->inline_bytes + 64, registry->epoch);
			transaction->opcode = header.opcode;
			transaction->disposition = REGISTRY_DISPATCH_COMMIT_AFTER_REPLY;
			transaction->active = true;
			out->rollback_required = true;
			out->rollback_handle = watch_send;
		}
		out->close_descriptor = true;
		return status;
	}

	uint64_t watch_identity, cursor, expected_epoch;
	status = zero_experimental_registry_wire_v1_parse_rescan_descriptor(descriptor_snapshot,
		descriptor_size, &watch_identity, &cursor, &expected_epoch);
	registry_rescan_page_t page;
	if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK)
		status = wire_status(registry_rescan_prepare(registry, completion->now_ns,
			enrollment_identity, watch_identity, cursor, expected_epoch,
			&transaction->rescan, &page));
	if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK && page.count != 0
			&& !completion->result_slice_reply_handle) {
		registry_rescan_abort(registry, &transaction->rescan);
		status = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED;
	}
	reply_begin(out, reply_opcode, 88, request_id, status);
	if(completion->result_slice_reply_handle) {
		out->rollback_required = true;
		if(completion->result_slice_branch)
			out->rollback_branch = completion->result_slice_branch;
		else
			out->rollback_handle = completion->result_slice_reply_handle;
	}
	if(status == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK) {
		if(transaction->rescan.active) {
			out->rescan_transaction = transaction->rescan;
			out->rescan_commit_required = true;
		}
		write_u64(out->inline_bytes + 40, page.snapshot_sequence);
		write_u64(out->inline_bytes + 48, page.next_cursor);
		write_u64(out->inline_bytes + 56,
			page.count ? completion->result_slice_reply_handle : 0);
		write_u32(out->inline_bytes + 64, page.count);
		write_u32(out->inline_bytes + 68, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE);
		write_u64(out->inline_bytes + 72, registry->epoch);
		transaction->opcode = header.opcode;
		transaction->disposition = REGISTRY_DISPATCH_COMMIT_AFTER_REPLY;
		transaction->active = true;
	}
	out->close_descriptor = true;
	return status;
}

zero_experimental_registry_wire_v1_status_t zero_experimental_registry_wire_v1_dispatch_commit(registry_t *registry,
		registry_dispatch_tx_t *transaction) {
	if(!registry || !transaction || !transaction->active
			|| transaction->disposition != REGISTRY_DISPATCH_COMMIT_AFTER_REPLY)
		return ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT;
	registry_status_t status;
	switch(transaction->opcode) {
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH:
			status = registry_publish_commit(registry, &transaction->publish,
				transaction->listener, transaction->lease, NULL);
			break;
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH:
			status = registry_unpublish_commit(registry,
				&transaction->unpublish);
			break;
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT:
			status = registry_connect_commit(registry, &transaction->connect,
				transaction->installed_client_handle, NULL, NULL);
			break;
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE:
			status = registry_watch_create_commit(registry,
				&transaction->watch);
			break;
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN:
			status = registry_rescan_commit(registry, &transaction->rescan);
			break;
		default:
			status = REGISTRY_INVALID_ARGUMENT;
			break;
	}
	transaction->active = false;
	return wire_status(status);
}

void zero_experimental_registry_wire_v1_dispatch_abort(registry_t *registry,
		registry_dispatch_tx_t *transaction) {
	if(!transaction || !transaction->active) return;
	switch(transaction->opcode) {
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH:
			registry_publish_abort(registry, &transaction->publish);
			break;
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH:
			registry_unpublish_abort(registry, &transaction->unpublish);
			break;
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT:
			registry_connect_abort(registry, &transaction->connect);
			break;
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE:
			registry_watch_create_abort(registry, &transaction->watch);
			break;
		case ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN:
			registry_rescan_abort(registry, &transaction->rescan);
			break;
		default:
			break;
	}
	if(registry && (transaction->opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH
			|| transaction->opcode == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT)
			&& registry->next_incarnation
				== transaction->previous_next_incarnation + 1)
		registry->next_incarnation = transaction->previous_next_incarnation;
	transaction->active = false;
}
