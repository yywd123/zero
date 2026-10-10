#pragma once

#include <service/experimental/registry.h>

#define REGISTRY_PRIVATE static inline

REGISTRY_PRIVATE void bytes_zero(void *buffer, size_t size) {
	uint8_t *bytes = buffer;
	for(size_t i = 0; i < size; i++) bytes[i] = 0;
}

REGISTRY_PRIVATE bool bytes_equal(const void *first, const void *second,
		size_t size) {
	const uint8_t *a = first;
	const uint8_t *b = second;
	for(size_t i = 0; i < size; i++) if(a[i] != b[i]) return false;
	return true;
}

REGISTRY_PRIVATE int bytes_compare(const void *first, size_t first_size,
		const void *second, size_t second_size) {
	const uint8_t *a = first;
	const uint8_t *b = second;
	size_t common = first_size < second_size ? first_size : second_size;
	for(size_t i = 0; i < common; i++) {
		if(a[i] < b[i]) return -1;
		if(a[i] > b[i]) return 1;
	}
	return first_size < second_size ? -1 : first_size > second_size ? 1 : 0;
}

REGISTRY_PRIVATE bool bytes_zeroed(const void *buffer, size_t size) {
	const uint8_t *bytes = buffer;
	for(size_t i = 0; i < size; i++) if(bytes[i] != 0) return false;
	return true;
}

REGISTRY_PRIVATE void bytes_copy(void *destination, const void *source,
		size_t size) {
	uint8_t *out = destination;
	const uint8_t *in = source;
	for(size_t i = 0; i < size; i++) out[i] = in[i];
}

static bool key_valid(const registry_key_t *key);
static bool properties_valid(const registry_property_t *properties,
	uint8_t count);

REGISTRY_PRIVATE bool registry_enter(registry_t *registry) {
	if(!registry) return false;
	if(registry->owner_assert)
		registry->owner_assert(registry->owner_assert_context);
	return !registry->failed;
}

REGISTRY_PRIVATE bool identity_allocate(registry_t *registry,
		uint64_t *next,
		uint64_t *out_identity) {
	if(*next == 0 || *next == UINT64_MAX) {
		registry->failed = true;
		return false;
	}
	*out_identity = *next;
	(*next)++;
	return true;
}

REGISTRY_PRIVATE bool incarnation_allocate(registry_t *registry,
		uint64_t *out_incarnation) {
	return identity_allocate(registry, &registry->next_incarnation,
		out_incarnation);
}

REGISTRY_PRIVATE uint16_t read_u16(const uint8_t *bytes) {
	return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

REGISTRY_PRIVATE uint32_t read_u32(const uint8_t *bytes) {
	return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8
		| (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

REGISTRY_PRIVATE uint64_t read_u64(const uint8_t *bytes) {
	return (uint64_t)read_u32(bytes) | (uint64_t)read_u32(bytes + 4) << 32;
}

REGISTRY_PRIVATE void write_u16(uint8_t *bytes, uint16_t value) {
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
}

REGISTRY_PRIVATE void write_u32(uint8_t *bytes, uint32_t value) {
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
	bytes[2] = (uint8_t)(value >> 16);
	bytes[3] = (uint8_t)(value >> 24);
}

REGISTRY_PRIVATE void write_u64(uint8_t *bytes, uint64_t value) {
	write_u32(bytes, (uint32_t)value);
	write_u32(bytes + 4, (uint32_t)(value >> 32));
}

REGISTRY_PRIVATE bool key_equal(const registry_key_t *first,
		const registry_key_t *second) {
	return first->name_length == second->name_length
		&& bytes_equal(first->interface_id, second->interface_id, 16)
		&& bytes_equal(first->name, second->name, first->name_length);
}

REGISTRY_PRIVATE bool key_valid(const registry_key_t *key) {
	if(!key || key->name_length == 0 || key->name_length > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX)
		return false;
	bool interface_nonzero = false;
	for(size_t i = 0; i < 16; i++) interface_nonzero |= key->interface_id[i] != 0;
	if(!interface_nonzero || key->name[0] == '/'
			|| key->name[key->name_length - 1] == '/') return false;
	bool segment_start = true;
	for(size_t i = 0; i < key->name_length; i++) {
		char c = key->name[i];
		bool allowed = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
			|| (c >= '0' && c <= '9') || c == '.' || c == '_'
			|| c == '-' || c == '/';
		if(!allowed) return false;
		if(c == '/') {
			if(segment_start) return false;
			segment_start = true;
			continue;
		}
		if(segment_start && c == '.'
				&& (i + 1 == key->name_length || key->name[i + 1] == '/'))
			return false;
		if(segment_start && c == '.' && i + 1 < key->name_length
				&& key->name[i + 1] == '.'
				&& (i + 2 == key->name_length || key->name[i + 2] == '/'))
			return false;
		segment_start = false;
	}
	return true;
}

static bool property_key_byte_valid(uint8_t byte) {
	return (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9')
		|| byte == '.' || byte == '_' || byte == '-';
}

REGISTRY_PRIVATE bool properties_valid(
		const registry_property_t *properties,
		uint8_t count) {
	if(count > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX || (count != 0 && !properties))
		return false;
	for(uint8_t i = 0; i < count; i++) {
		const registry_property_t *property = &properties[i];
		if(property->key_length == 0
				|| property->key_length > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX
				|| property->value_length > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX)
			return false;
		for(uint8_t k = 0; k < property->key_length; k++)
			if(!property_key_byte_valid(property->key[k])) return false;
		if(property->key[0] == '.' || property->key[0] == '-'
				|| property->key[property->key_length - 1] == '.'
				|| property->key[property->key_length - 1] == '-'
				|| !bytes_zeroed(property->key + property->key_length,
					ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX - property->key_length)
				|| !bytes_zeroed(property->value + property->value_length,
					ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX - property->value_length))
			return false;
		if(i != 0 && bytes_compare(properties[i - 1].key,
			properties[i - 1].key_length, property->key,
			property->key_length) >= 0) return false;
	}
	return true;
}

REGISTRY_PRIVATE bool properties_match(
		const registry_publication_t *publication,
		const registry_property_t *requested, uint8_t requested_count) {
	if(!properties_valid(requested, requested_count)) return false;
	uint8_t provider = 0;
	for(uint8_t request = 0; request < requested_count; request++) {
		while(provider < publication->property_count
				&& bytes_compare(publication->properties[provider].key,
					publication->properties[provider].key_length,
					requested[request].key, requested[request].key_length) < 0)
			provider++;
		if(provider == publication->property_count
				|| publication->properties[provider].key_length
					!= requested[request].key_length
				|| publication->properties[provider].value_length
					!= requested[request].value_length
				|| !bytes_equal(publication->properties[provider].key,
					requested[request].key, requested[request].key_length)
				|| !bytes_equal(publication->properties[provider].value,
					requested[request].value, requested[request].value_length))
			return false;
	}
	return true;
}

REGISTRY_PRIVATE registry_enrollment_t *enrollment_find(
		registry_t *registry,
		uint64_t identity) {
	for(size_t i = 0; i < REGISTRY_MAX_ENROLLMENTS; i++)
		if(registry->enrollments[i].occupied
				&& registry->enrollments[i].identity == identity)
			return &registry->enrollments[i];
	return NULL;
}

REGISTRY_PRIVATE bool watch_matches(const registry_watch_t *watch,
		const registry_key_t *key) {
	if(watch->filter.name_length > key->name_length
			|| !bytes_equal(watch->filter.name, key->name,
				watch->filter.name_length)) return false;
	return !watch->interface_present || bytes_equal(watch->filter.interface_id,
		key->interface_id, 16);
}

REGISTRY_PRIVATE bool prefix_valid(const registry_key_t *filter,
		bool interface_present) {
	if(!filter || filter->name_length > ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX) return false;
	if(interface_present && bytes_zeroed(filter->interface_id, 16)) return false;
	if(filter->name_length == 0) return true;
	if(filter->name[0] == '/' || !bytes_zeroed(filter->name + filter->name_length,
			ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX - filter->name_length)) return false;
	bool segment_start = true;
	for(uint8_t i = 0; i < filter->name_length; i++) {
		uint8_t c = (uint8_t)filter->name[i];
		bool allowed = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
			|| (c >= '0' && c <= '9') || c == '.' || c == '_'
			|| c == '-' || c == '/';
		if(!allowed) return false;
		if(c == '/') {
			if(segment_start) return false;
			segment_start = true;
			continue;
		}
		if(segment_start && c == '.'
				&& (i + 1 == filter->name_length || filter->name[i + 1] == '/'))
			return false;
		if(segment_start && c == '.' && i + 1 < filter->name_length
				&& filter->name[i + 1] == '.'
				&& (i + 2 == filter->name_length || filter->name[i + 2] == '/'))
			return false;
		segment_start = false;
	}
	return true;
}

REGISTRY_PRIVATE registry_watch_t *watch_find(registry_t *registry,
		uint64_t identity) {
	for(size_t i = 0; i < REGISTRY_MAX_WATCHES; i++)
		if(registry->watches[i].occupied
				&& registry->watches[i].identity == identity)
			return &registry->watches[i];
	return NULL;
}

REGISTRY_PRIVATE void serialize_properties(uint8_t *bytes, uint32_t offset,
		const registry_property_t *properties, uint8_t count) {
	for(uint8_t i = 0; i < count; i++) {
		uint8_t *record = bytes + offset
		+ i * sizeof(zero_experimental_registry_wire_v1_property_record_t);
		record[0] = properties[i].key_length;
		record[1] = properties[i].value_length;
		bytes_copy(record + 4, properties[i].key, properties[i].key_length);
		bytes_copy(record + 28, properties[i].value,
			properties[i].value_length);
	}
}

REGISTRY_PRIVATE void watch_enqueue(registry_watch_t *watch,
		const registry_event_t *event) {
	if(watch->overflow_pending) return;
	if(watch->count == REGISTRY_WATCH_QUEUE_DEPTH) {
		watch->overflow_pending = true;
		watch->overflow_from_sequence = event->sequence;
		return;
	}
	uint8_t index = (uint8_t)((watch->head + watch->count)
		% REGISTRY_WATCH_QUEUE_DEPTH);
	watch->queue[index] = *event;
	watch->count++;
}

REGISTRY_PRIVATE void emit_event(registry_t *registry,
		const registry_publication_t *publication, uint16_t type,
		uint16_t reason) {
	registry_event_t event = {
		.key = publication->key,
		.generation = publication->generation,
		.sequence = publication->sequence,
		.type = type,
		.remove_reason = reason,
		.major = publication->major,
		.minor = publication->minor,
	};
	for(size_t i = 0; i < REGISTRY_MAX_WATCHES; i++)
		if(registry->watches[i].occupied
				&& watch_matches(&registry->watches[i], &publication->key))
			watch_enqueue(&registry->watches[i], &event);
}

REGISTRY_PRIVATE int generation_slot(registry_t *registry,
		const registry_key_t *key, bool create) {
	int free_slot = -1;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		if(registry->generation_key_used[i]
				&& key_equal(&registry->generation_keys[i], key)) return (int)i;
		if(!registry->generation_key_used[i] && free_slot < 0) free_slot = (int)i;
	}
	if(create && free_slot >= 0) {
		registry->generation_key_used[free_slot] = true;
		registry->generation_keys[free_slot] = *key;
	}
	return create ? free_slot : -1;
}
