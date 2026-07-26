#include <service/registry_v1.h>

static void bytes_zero(void *buffer, size_t size) {
	uint8_t *bytes = buffer;
	for(size_t i = 0; i < size; i++) bytes[i] = 0;
}

static bool bytes_equal(const void *first, const void *second, size_t size) {
	const uint8_t *a = first;
	const uint8_t *b = second;
	for(size_t i = 0; i < size; i++) if(a[i] != b[i]) return false;
	return true;
}

static int bytes_compare(const void *first, size_t first_size,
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

static bool bytes_zeroed(const void *buffer, size_t size) {
	const uint8_t *bytes = buffer;
	for(size_t i = 0; i < size; i++) if(bytes[i] != 0) return false;
	return true;
}

static void bytes_copy(void *destination, const void *source, size_t size) {
	uint8_t *out = destination;
	const uint8_t *in = source;
	for(size_t i = 0; i < size; i++) out[i] = in[i];
}

static bool key_valid(const registry_v1_key_t *key);
static bool properties_valid(const registry_v1_property_t *properties,
	uint8_t count);

static bool registry_enter(registry_v1_t *registry) {
	if(!registry) return false;
	if(registry->owner_assert)
		registry->owner_assert(registry->owner_assert_context);
	return !registry->failed;
}

static bool identity_allocate(registry_v1_t *registry, uint64_t *next,
		uint64_t *out_identity) {
	if(*next == 0 || *next == UINT64_MAX) {
		registry->failed = true;
		return false;
	}
	*out_identity = *next;
	(*next)++;
	return true;
}

static bool incarnation_allocate(registry_v1_t *registry,
		uint64_t *out_incarnation) {
	return identity_allocate(registry, &registry->next_incarnation,
		out_incarnation);
}

static uint16_t read_u16(const uint8_t *bytes) {
	return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

static uint32_t read_u32(const uint8_t *bytes) {
	return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8
		| (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static uint64_t read_u64(const uint8_t *bytes) {
	return (uint64_t)read_u32(bytes) | (uint64_t)read_u32(bytes + 4) << 32;
}

static void write_u16(uint8_t *bytes, uint16_t value) {
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
}

static void write_u32(uint8_t *bytes, uint32_t value) {
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
	bytes[2] = (uint8_t)(value >> 16);
	bytes[3] = (uint8_t)(value >> 24);
}

static void write_u64(uint8_t *bytes, uint64_t value) {
	write_u32(bytes, (uint32_t)value);
	write_u32(bytes + 4, (uint32_t)(value >> 32));
}

static registry_v1_status_t descriptor_validate(const void *snapshot,
		size_t snapshot_size, size_t fixed_size, const uint8_t **out_bytes) {
	if(!snapshot || !out_bytes || ((uintptr_t)snapshot & 7)
			|| snapshot_size < fixed_size
			|| snapshot_size > REGISTRY_V1_DESCRIPTOR_MAX)
		return REGISTRY_V1_INVALID_ARGUMENT;
	const uint8_t *bytes = snapshot;
	if(read_u32(bytes) != snapshot_size
			|| read_u16(bytes + 4) != REGISTRY_V1_DESCRIPTOR_VERSION
			|| read_u16(bytes + 6) != 0 || read_u64(bytes + 8) != 0)
		return REGISTRY_V1_INVALID_ARGUMENT;
	*out_bytes = bytes;
	return REGISTRY_V1_OK;
}

static registry_v1_status_t parse_key(const uint8_t *name,
		uint8_t name_length, const uint8_t interface_id[16],
		registry_v1_key_t *out_key) {
	if(!out_key || name_length == 0 || name_length > REGISTRY_V1_NAME_MAX
			|| !bytes_zeroed(name + name_length,
				REGISTRY_V1_NAME_MAX - name_length))
		return REGISTRY_V1_INVALID_ARGUMENT;
	bytes_zero(out_key, sizeof(*out_key));
	out_key->name_length = name_length;
	bytes_copy(out_key->name, name, name_length);
	bytes_copy(out_key->interface_id, interface_id, 16);
	return key_valid(out_key) ? REGISTRY_V1_OK : REGISTRY_V1_INVALID_ARGUMENT;
}

static registry_v1_status_t parse_properties(const uint8_t *bytes,
		size_t descriptor_size, size_t fixed_size, uint8_t count,
		uint32_t offset,
		registry_v1_property_t out_properties[REGISTRY_V1_PROPERTY_MAX]) {
	if(count > REGISTRY_V1_PROPERTY_MAX || (count == 0) != (offset == 0))
		return REGISTRY_V1_INVALID_ARGUMENT;
	if(count == 0) return REGISTRY_V1_OK;
	size_t property_bytes = (size_t)count * sizeof(registry_v1_property_record_t);
	if((offset & 7) || offset < fixed_size || offset > descriptor_size
			|| property_bytes > descriptor_size - offset)
		return REGISTRY_V1_INVALID_ARGUMENT;
	for(uint8_t i = 0; i < count; i++) {
		const uint8_t *record = bytes + offset
			+ i * sizeof(registry_v1_property_record_t);
		uint8_t key_length = record[0];
		uint8_t value_length = record[1];
		if(key_length == 0 || key_length > REGISTRY_V1_PROPERTY_KEY_MAX
				|| value_length > REGISTRY_V1_PROPERTY_VALUE_MAX
				|| read_u16(record + 2) != 0 || read_u32(record + 60) != 0
				|| !bytes_zeroed(record + 4 + key_length,
					REGISTRY_V1_PROPERTY_KEY_MAX - key_length)
				|| !bytes_zeroed(record + 28 + value_length,
					REGISTRY_V1_PROPERTY_VALUE_MAX - value_length))
			return REGISTRY_V1_INVALID_ARGUMENT;
		registry_v1_property_t *property = &out_properties[i];
		bytes_zero(property, sizeof(*property));
		property->key_length = key_length;
		property->value_length = value_length;
		bytes_copy(property->key, record + 4, key_length);
		bytes_copy(property->value, record + 28, value_length);
	}
	return properties_valid(out_properties, count)
		? REGISTRY_V1_OK : REGISTRY_V1_INVALID_ARGUMENT;
}

static bool key_equal(const registry_v1_key_t *first,
		const registry_v1_key_t *second) {
	return first->name_length == second->name_length
		&& bytes_equal(first->interface_id, second->interface_id, 16)
		&& bytes_equal(first->name, second->name, first->name_length);
}

static bool key_valid(const registry_v1_key_t *key) {
	if(!key || key->name_length == 0 || key->name_length > REGISTRY_V1_NAME_MAX)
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

static bool properties_valid(const registry_v1_property_t *properties,
		uint8_t count) {
	if(count > REGISTRY_V1_PROPERTY_MAX || (count != 0 && !properties))
		return false;
	for(uint8_t i = 0; i < count; i++) {
		const registry_v1_property_t *property = &properties[i];
		if(property->key_length == 0
				|| property->key_length > REGISTRY_V1_PROPERTY_KEY_MAX
				|| property->value_length > REGISTRY_V1_PROPERTY_VALUE_MAX)
			return false;
		for(uint8_t k = 0; k < property->key_length; k++)
			if(!property_key_byte_valid(property->key[k])) return false;
		if(property->key[0] == '.' || property->key[0] == '-'
				|| property->key[property->key_length - 1] == '.'
				|| property->key[property->key_length - 1] == '-'
				|| !bytes_zeroed(property->key + property->key_length,
					REGISTRY_V1_PROPERTY_KEY_MAX - property->key_length)
				|| !bytes_zeroed(property->value + property->value_length,
					REGISTRY_V1_PROPERTY_VALUE_MAX - property->value_length))
			return false;
		if(i != 0 && bytes_compare(properties[i - 1].key,
			properties[i - 1].key_length, property->key,
			property->key_length) >= 0) return false;
	}
	return true;
}

static bool properties_match(const registry_v1_publication_t *publication,
		const registry_v1_property_t *requested, uint8_t requested_count) {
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

static registry_v1_enrollment_t *enrollment_find(registry_v1_t *registry,
		uint64_t identity) {
	for(size_t i = 0; i < REGISTRY_V1_MAX_ENROLLMENTS; i++)
		if(registry->enrollments[i].occupied
				&& registry->enrollments[i].identity == identity)
			return &registry->enrollments[i];
	return NULL;
}

static bool watch_matches(const registry_v1_watch_t *watch,
		const registry_v1_key_t *key) {
	if(watch->filter.name_length > key->name_length
			|| !bytes_equal(watch->filter.name, key->name,
				watch->filter.name_length)) return false;
	return !watch->interface_present || bytes_equal(watch->filter.interface_id,
		key->interface_id, 16);
}

static bool prefix_valid(const registry_v1_key_t *filter,
		bool interface_present) {
	if(!filter || filter->name_length > REGISTRY_V1_NAME_MAX) return false;
	if(interface_present && bytes_zeroed(filter->interface_id, 16)) return false;
	if(filter->name_length == 0) return true;
	if(filter->name[0] == '/' || !bytes_zeroed(filter->name + filter->name_length,
			REGISTRY_V1_NAME_MAX - filter->name_length)) return false;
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

static void watch_enqueue(registry_v1_watch_t *watch,
		const registry_v1_event_t *event) {
	if(watch->overflow_pending) return;
	if(watch->count == REGISTRY_V1_WATCH_QUEUE_DEPTH) {
		watch->overflow_pending = true;
		watch->overflow_from_sequence = event->sequence;
		return;
	}
	uint8_t index = (uint8_t)((watch->head + watch->count)
		% REGISTRY_V1_WATCH_QUEUE_DEPTH);
	watch->queue[index] = *event;
	watch->count++;
}

static void emit_event(registry_v1_t *registry,
		const registry_v1_publication_t *publication, uint16_t type,
		uint16_t reason) {
	registry_v1_event_t event = {
		.key = publication->key,
		.generation = publication->generation,
		.sequence = publication->sequence,
		.type = type,
		.remove_reason = reason,
		.major = publication->major,
		.minor = publication->minor,
	};
	for(size_t i = 0; i < REGISTRY_V1_MAX_WATCHES; i++)
		if(registry->watches[i].occupied
				&& watch_matches(&registry->watches[i], &publication->key))
			watch_enqueue(&registry->watches[i], &event);
}

static int generation_slot(registry_v1_t *registry,
		const registry_v1_key_t *key, bool create) {
	int free_slot = -1;
	for(size_t i = 0; i < REGISTRY_V1_MAX_PUBLICATIONS; i++) {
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

void registry_v1_init(registry_v1_t *registry, uint64_t epoch) {
	if(!registry) return;
	bytes_zero(registry, sizeof(*registry));
	registry->epoch = epoch ? epoch : 1;
	registry->next_watch_identity = 1;
	registry->next_cursor_identity = 1;
	registry->next_incarnation = 1;
}

void registry_v1_set_owner_assert(registry_v1_t *registry,
		registry_v1_owner_assert_fn owner_assert, void *context) {
	if(!registry) return;
	registry->owner_assert = owner_assert;
	registry->owner_assert_context = context;
}

registry_v1_status_t registry_v1_enroll(registry_v1_t *registry,
		uint64_t identity, uint64_t install_capability, uint64_t control_endpoint,
		uint32_t policy_class, bool provider) {
	if(!registry || !identity || !install_capability || !control_endpoint)
		return REGISTRY_V1_INVALID_ARGUMENT;
	if(!registry_enter(registry)) return REGISTRY_V1_INTERNAL_ERROR;
	if(enrollment_find(registry, identity)) return REGISTRY_V1_ALREADY_EXISTS;
	for(size_t i = 0; i < REGISTRY_V1_MAX_ENROLLMENTS; i++) {
		if(registry->enrollments[i].occupied) continue;
		registry->enrollments[i] = (registry_v1_enrollment_t) {
			.identity = identity,
			.install_capability = install_capability,
			.control_endpoint = control_endpoint,
			.policy_class = policy_class,
			.provider = provider,
			.occupied = true,
		};
		return REGISTRY_V1_OK;
	}
	return REGISTRY_V1_RESOURCE_EXHAUSTED;
}

registry_v1_status_t registry_v1_publish_prepare(registry_v1_t *registry,
		uint64_t provider_identity, const registry_v1_key_t *key, uint16_t major,
		uint16_t minor, uint64_t provider_nonce, uint64_t expected_generation,
		registry_v1_publish_tx_t *transaction) {
	return registry_v1_publish_prepare_properties(registry, provider_identity,
		key, major, minor, NULL, 0, provider_nonce, expected_generation,
		transaction);
}

registry_v1_status_t registry_v1_publish_prepare_properties(
		registry_v1_t *registry, uint64_t provider_identity,
		const registry_v1_key_t *key, uint16_t major, uint16_t minor,
		const registry_v1_property_t *properties, uint8_t property_count,
		uint64_t provider_nonce, uint64_t expected_generation,
		registry_v1_publish_tx_t *transaction) {
	if(!registry || !transaction || !key_valid(key) || major == 0
			|| !properties_valid(properties, property_count)
			|| provider_nonce == 0) return REGISTRY_V1_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	if(!registry_enter(registry)) return REGISTRY_V1_INTERNAL_ERROR;
	registry_v1_enrollment_t *provider = enrollment_find(registry,
		provider_identity);
	if(!provider || !provider->provider) return REGISTRY_V1_NOT_AUTHORIZED;
	int free_slot = -1;
	for(size_t i = 0; i < REGISTRY_V1_MAX_PUBLICATIONS; i++) {
		if(registry->publications[i].state == REGISTRY_V1_PUBLICATION_FREE) {
			if(free_slot < 0) free_slot = (int)i;
			continue;
		}
		if(key_equal(&registry->publications[i].key, key))
			return REGISTRY_V1_ALREADY_EXISTS;
	}
	if(free_slot < 0) return REGISTRY_V1_RESOURCE_EXHAUSTED;
	int floor_slot = generation_slot(registry, key, false);
	uint64_t floor = floor_slot < 0 ? 0 : registry->generation_floor[floor_slot];
	if(expected_generation != floor) return REGISTRY_V1_STALE_GENERATION;
	if(floor == UINT64_MAX) {
		registry->failed = true;
		return REGISTRY_V1_RESOURCE_EXHAUSTED;
	}
	uint64_t incarnation;
	if(!incarnation_allocate(registry, &incarnation))
		return REGISTRY_V1_RESOURCE_EXHAUSTED;
	if(floor_slot < 0) {
		floor_slot = generation_slot(registry, key, true);
		if(floor_slot < 0) return REGISTRY_V1_RESOURCE_EXHAUSTED;
	}
	registry->publications[free_slot] = (registry_v1_publication_t) {
		.key = *key,
		.provider_identity = provider_identity,
		.provider_nonce = provider_nonce,
		.generation = floor + 1,
		.incarnation = incarnation,
		.major = major,
		.minor = minor,
		.property_count = property_count,
		.state = REGISTRY_V1_PUBLICATION_PREPARED,
	};
	for(uint8_t i = 0; i < property_count; i++)
		registry->publications[free_slot].properties[i] = properties[i];
	*transaction = (registry_v1_publish_tx_t) {
		.slot = (uint16_t)free_slot,
		.provider_identity = provider_identity,
		.generation = floor + 1,
		.incarnation = incarnation,
		.active = true,
	};
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_publish_commit(registry_v1_t *registry,
		registry_v1_publish_tx_t *transaction, uint64_t listener, uint64_t lease,
		uint64_t *out_generation) {
	if(!registry || !transaction || !transaction->active
			|| transaction->slot >= REGISTRY_V1_MAX_PUBLICATIONS)
		return REGISTRY_V1_INVALID_ARGUMENT;
	if(!listener || !lease) {
		registry_v1_publish_abort(registry, transaction);
		return REGISTRY_V1_INVALID_ARGUMENT;
	}
	if(!registry_enter(registry)) {
		registry_v1_publish_abort(registry, transaction);
		return REGISTRY_V1_INTERNAL_ERROR;
	}
	registry_v1_publication_t *publication =
		&registry->publications[transaction->slot];
	if(publication->state != REGISTRY_V1_PUBLICATION_PREPARED
			|| publication->provider_identity != transaction->provider_identity
			|| publication->generation != transaction->generation
			|| publication->incarnation != transaction->incarnation) {
		transaction->active = false;
		return REGISTRY_V1_STALE_GENERATION;
	}
	int floor_slot = generation_slot(registry, &publication->key, false);
	if(floor_slot < 0 || registry->sequence == UINT64_MAX) {
		registry->failed = true;
		registry_v1_publish_abort(registry, transaction);
		return REGISTRY_V1_RESOURCE_EXHAUSTED;
	}
	publication->listener = listener;
	publication->lease = lease;
	publication->state = REGISTRY_V1_PUBLICATION_LIVE;
	publication->sequence = ++registry->sequence;
	registry->generation_floor[floor_slot] = publication->generation;
	transaction->active = false;
	if(out_generation) *out_generation = publication->generation;
	emit_event(registry, publication, REGISTRY_V1_EVENT_ADDED, 0);
	return REGISTRY_V1_OK;
}

void registry_v1_publish_abort(registry_v1_t *registry,
		registry_v1_publish_tx_t *transaction) {
	if(!registry || !transaction || !transaction->active
			|| transaction->slot >= REGISTRY_V1_MAX_PUBLICATIONS) return;
	registry_v1_publication_t *publication =
		&registry->publications[transaction->slot];
	if(publication->state == REGISTRY_V1_PUBLICATION_PREPARED
			&& publication->generation == transaction->generation
			&& publication->provider_identity == transaction->provider_identity
			&& publication->incarnation == transaction->incarnation) {
		int floor_slot = generation_slot(registry, &publication->key, false);
		if(floor_slot >= 0 && registry->generation_floor[floor_slot] == 0) {
			registry->generation_key_used[floor_slot] = false;
			bytes_zero(&registry->generation_keys[floor_slot],
				sizeof(registry->generation_keys[floor_slot]));
		}
		bytes_zero(publication, sizeof(*publication));
	}
	transaction->active = false;
}

static registry_v1_status_t remove_publication(registry_v1_t *registry,
		registry_v1_publication_t *publication, uint16_t reason) {
	if(registry->sequence == UINT64_MAX) {
		registry->failed = true;
		return REGISTRY_V1_RESOURCE_EXHAUSTED;
	}
	publication->state = REGISTRY_V1_PUBLICATION_REMOVING;
	publication->sequence = ++registry->sequence;
	emit_event(registry, publication, REGISTRY_V1_EVENT_REMOVED, reason);
	bytes_zero(publication, sizeof(*publication));
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_unpublish(registry_v1_t *registry,
		uint64_t provider_identity, const registry_v1_key_t *key,
		uint64_t generation, uint16_t reason) {
	if(!registry || !key_valid(key)) return REGISTRY_V1_INVALID_ARGUMENT;
	if(!registry_enter(registry)) return REGISTRY_V1_INTERNAL_ERROR;
	for(size_t i = 0; i < REGISTRY_V1_MAX_PUBLICATIONS; i++) {
		registry_v1_publication_t *publication = &registry->publications[i];
		if(publication->state != REGISTRY_V1_PUBLICATION_LIVE
				|| !key_equal(&publication->key, key)) continue;
		if(publication->provider_identity != provider_identity)
			return REGISTRY_V1_NOT_AUTHORIZED;
		if(publication->generation != generation)
			return REGISTRY_V1_STALE_GENERATION;
		return remove_publication(registry, publication, reason);
	}
	return REGISTRY_V1_NOT_FOUND;
}

void registry_v1_provider_dead(registry_v1_t *registry,
		uint64_t provider_identity, uint16_t reason) {
	if(!registry_enter(registry)) return;
	for(size_t i = 0; i < REGISTRY_V1_MAX_PUBLICATIONS; i++)
		if(registry->publications[i].state == REGISTRY_V1_PUBLICATION_LIVE
				&& registry->publications[i].provider_identity == provider_identity)
			(void)remove_publication(registry, &registry->publications[i], reason);
}

registry_v1_status_t registry_v1_connect_prepare(registry_v1_t *registry,
		uint64_t client_identity, const registry_v1_key_t *key, uint16_t major,
		uint16_t minimum_minor, uint64_t minimum_generation,
		registry_v1_connect_tx_t *transaction) {
	return registry_v1_connect_prepare_properties(registry, client_identity,
		key, major, minimum_minor, NULL, 0, minimum_generation, transaction);
}

registry_v1_status_t registry_v1_connect_prepare_properties(
		registry_v1_t *registry, uint64_t client_identity,
		const registry_v1_key_t *key, uint16_t major, uint16_t minimum_minor,
		const registry_v1_property_t *properties, uint8_t property_count,
		uint64_t minimum_generation, registry_v1_connect_tx_t *transaction) {
	if(!registry || !transaction || !key_valid(key) || major == 0
			|| !properties_valid(properties, property_count))
		return REGISTRY_V1_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	if(!registry_enter(registry)) return REGISTRY_V1_INTERNAL_ERROR;
	if(!enrollment_find(registry, client_identity))
		return REGISTRY_V1_NOT_AUTHORIZED;
	int transaction_slot = -1;
	for(size_t i = 0; i < REGISTRY_V1_MAX_PUBLICATIONS; i++)
		if(registry->connect_incarnations[i] == 0) {
			transaction_slot = (int)i;
			break;
		}
	if(transaction_slot < 0) return REGISTRY_V1_RESOURCE_EXHAUSTED;
	for(size_t i = 0; i < REGISTRY_V1_MAX_PUBLICATIONS; i++) {
		registry_v1_publication_t *publication = &registry->publications[i];
		if(publication->state != REGISTRY_V1_PUBLICATION_LIVE
				|| !key_equal(&publication->key, key)) continue;
		if(publication->major != major || publication->minor < minimum_minor)
			return REGISTRY_V1_NOT_FOUND;
		if(!properties_match(publication, properties, property_count))
			return REGISTRY_V1_NOT_FOUND;
		if(publication->generation < minimum_generation)
			return REGISTRY_V1_STALE_GENERATION;
		uint64_t incarnation;
		if(!incarnation_allocate(registry, &incarnation))
			return REGISTRY_V1_RESOURCE_EXHAUSTED;
		registry->connect_incarnations[transaction_slot] = incarnation;
		*transaction = (registry_v1_connect_tx_t) {
			.slot = (uint16_t)i,
			.transaction_slot = (uint16_t)transaction_slot,
			.client_identity = client_identity,
			.generation = publication->generation,
			.listener = publication->listener,
			.publication_incarnation = publication->incarnation,
			.incarnation = incarnation,
			.selected_major = publication->major,
			.selected_minor = publication->minor,
			.active = true,
		};
		return REGISTRY_V1_OK;
	}
	return REGISTRY_V1_NOT_FOUND;
}

registry_v1_status_t registry_v1_connect_commit(registry_v1_t *registry,
		registry_v1_connect_tx_t *transaction, uint64_t installed_handle,
		uint64_t *out_handle, uint64_t *out_generation) {
	if(!registry || !transaction || !transaction->active || !installed_handle
			|| transaction->slot >= REGISTRY_V1_MAX_PUBLICATIONS
			|| transaction->transaction_slot >= REGISTRY_V1_MAX_PUBLICATIONS)
		return REGISTRY_V1_INVALID_ARGUMENT;
	if(!registry_enter(registry)) {
		registry_v1_connect_abort(registry, transaction);
		return REGISTRY_V1_INTERNAL_ERROR;
	}
	if(registry->connect_incarnations[transaction->transaction_slot]
			!= transaction->incarnation) {
		transaction->active = false;
		return REGISTRY_V1_STALE_GENERATION;
	}
	registry_v1_publication_t *publication =
		&registry->publications[transaction->slot];
	if(publication->state != REGISTRY_V1_PUBLICATION_LIVE) {
		registry_v1_connect_abort(registry, transaction);
		return REGISTRY_V1_PROVIDER_DEAD;
	}
	if(publication->generation != transaction->generation
			|| publication->listener != transaction->listener
			|| publication->incarnation != transaction->publication_incarnation) {
		registry_v1_connect_abort(registry, transaction);
		return REGISTRY_V1_STALE_GENERATION;
	}
	registry_v1_connect_abort(registry, transaction);
	if(out_handle) *out_handle = installed_handle;
	if(out_generation) *out_generation = publication->generation;
	return REGISTRY_V1_OK;
}

void registry_v1_connect_abort(registry_v1_t *registry,
		registry_v1_connect_tx_t *transaction) {
	if(!transaction) return;
	if(registry && transaction->active
			&& transaction->transaction_slot < REGISTRY_V1_MAX_PUBLICATIONS
			&& registry->connect_incarnations[transaction->transaction_slot]
				== transaction->incarnation)
		registry->connect_incarnations[transaction->transaction_slot] = 0;
	transaction->active = false;
}

registry_v1_status_t registry_v1_watch_create(registry_v1_t *registry,
		uint64_t client_identity, const registry_v1_key_t *filter,
		bool interface_present, uint64_t event_endpoint, bool include_existing,
		uint64_t *out_watch_identity) {
	if(!registry || !filter || !event_endpoint || !out_watch_identity
			|| !prefix_valid(filter, interface_present))
		return REGISTRY_V1_INVALID_ARGUMENT;
	if(!registry_enter(registry)) return REGISTRY_V1_INTERNAL_ERROR;
	if(!enrollment_find(registry, client_identity))
		return REGISTRY_V1_NOT_AUTHORIZED;
	for(size_t i = 0; i < REGISTRY_V1_MAX_WATCHES; i++) {
		if(registry->watches[i].occupied) continue;
		uint64_t identity;
		if(!identity_allocate(registry, &registry->next_watch_identity,
				&identity)) {
			return REGISTRY_V1_RESOURCE_EXHAUSTED;
		}
		registry_v1_watch_t *watch = &registry->watches[i];
		bytes_zero(watch, sizeof(*watch));
		watch->identity = identity;
		watch->client_identity = client_identity;
		watch->event_endpoint = event_endpoint;
		watch->filter = *filter;
		watch->interface_present = interface_present;
		watch->occupied = true;
		*out_watch_identity = identity;
		if(include_existing) {
			for(size_t p = 0; p < REGISTRY_V1_MAX_PUBLICATIONS; p++) {
				registry_v1_publication_t *publication = &registry->publications[p];
				if(publication->state == REGISTRY_V1_PUBLICATION_LIVE
						&& watch_matches(watch, &publication->key)) {
					registry_v1_event_t event = {
						.key = publication->key,
						.generation = publication->generation,
						.sequence = publication->sequence,
						.type = REGISTRY_V1_EVENT_ADDED,
						.major = publication->major,
						.minor = publication->minor,
					};
					watch_enqueue(watch, &event);
				}
			}
		}
		return REGISTRY_V1_OK;
	}
	return REGISTRY_V1_RESOURCE_EXHAUSTED;
}

static registry_v1_watch_t *watch_find(registry_v1_t *registry,
		uint64_t identity) {
	for(size_t i = 0; i < REGISTRY_V1_MAX_WATCHES; i++)
		if(registry->watches[i].occupied
				&& registry->watches[i].identity == identity)
			return &registry->watches[i];
	return NULL;
}

registry_v1_status_t registry_v1_watch_pop(registry_v1_t *registry,
		uint64_t client_identity, uint64_t watch_identity,
		registry_v1_event_t *out_event) {
	if(!registry || !out_event) return REGISTRY_V1_INVALID_ARGUMENT;
	if(!registry_enter(registry)) return REGISTRY_V1_INTERNAL_ERROR;
	registry_v1_watch_t *watch = watch_find(registry, watch_identity);
	if(!watch) return REGISTRY_V1_NOT_FOUND;
	if(watch->client_identity != client_identity)
		return REGISTRY_V1_NOT_AUTHORIZED;
	if(watch->count == 0) return watch->overflow_pending
		? REGISTRY_V1_OVERFLOW_REQUIRED : REGISTRY_V1_NOT_FOUND;
	*out_event = watch->queue[watch->head];
	watch->head = (uint8_t)((watch->head + 1) % REGISTRY_V1_WATCH_QUEUE_DEPTH);
	watch->count--;
	if(watch->overflow_pending && watch->count < REGISTRY_V1_WATCH_QUEUE_DEPTH) {
		registry_v1_event_t overflow = {
			.type = REGISTRY_V1_EVENT_OVERFLOW,
			.sequence = watch->overflow_from_sequence,
		};
		uint8_t index = (uint8_t)((watch->head + watch->count)
			% REGISTRY_V1_WATCH_QUEUE_DEPTH);
		watch->queue[index] = overflow;
		watch->count++;
		watch->overflow_pending = false;
	}
	return REGISTRY_V1_OK;
}

static registry_v1_cursor_t *cursor_find(registry_v1_t *registry,
		uint64_t identity) {
	for(size_t i = 0; i < REGISTRY_V1_MAX_CURSORS; i++)
		if(registry->cursors[i].occupied
				&& registry->cursors[i].identity == identity)
			return &registry->cursors[i];
	return NULL;
}

static void snapshot_record_copy(registry_v1_snapshot_record_t *record,
		const registry_v1_publication_t *publication, uint64_t epoch) {
	*record = (registry_v1_snapshot_record_t) {
		.key = publication->key,
		.generation = publication->generation,
		.provider_nonce = publication->provider_nonce,
		.sequence = publication->sequence,
		.epoch = epoch,
		.major = publication->major,
		.minor = publication->minor,
		.property_count = publication->property_count,
	};
	for(uint8_t i = 0; i < publication->property_count; i++)
		record->properties[i] = publication->properties[i];
}

registry_v1_status_t registry_v1_rescan_prepare(registry_v1_t *registry,
		uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
		uint64_t cursor, uint64_t expected_epoch,
		registry_v1_rescan_tx_t *transaction,
		registry_v1_rescan_page_t *out_page) {
	if(!registry || !transaction || !out_page) return REGISTRY_V1_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	transaction->cursor_slot = UINT16_MAX;
	bytes_zero(out_page, sizeof(*out_page));
	if(!registry_enter(registry)) return REGISTRY_V1_INTERNAL_ERROR;
	if(expected_epoch != registry->epoch) return REGISTRY_V1_STALE_GENERATION;
	registry_v1_watch_t *watch = watch_find(registry, watch_identity);
	if(!watch) return REGISTRY_V1_NOT_FOUND;
	if(watch->client_identity != client_identity)
		return REGISTRY_V1_NOT_AUTHORIZED;
	registry_v1_cursor_t temporary = {0};
	registry_v1_cursor_t *snapshot = &temporary;
	int cursor_slot = -1;
	if(cursor != 0) {
		snapshot = cursor_find(registry, cursor);
		if(!snapshot || snapshot->watch_identity != watch_identity
				|| now_ns > snapshot->expiry_ns) {
			if(snapshot) bytes_zero(snapshot, sizeof(*snapshot));
			return REGISTRY_V1_STALE_GENERATION;
		}
		cursor_slot = (int)(snapshot - registry->cursors);
	} else {
		snapshot->watch_identity = watch_identity;
		snapshot->snapshot_sequence = registry->sequence;
		for(size_t i = 0; i < REGISTRY_V1_MAX_PUBLICATIONS; i++)
			if(registry->publications[i].state == REGISTRY_V1_PUBLICATION_LIVE
					&& watch_matches(watch, &registry->publications[i].key))
				snapshot_record_copy(&snapshot->records[snapshot->count++],
					&registry->publications[i], registry->epoch);
	}
	out_page->snapshot_sequence = snapshot->snapshot_sequence;
	out_page->epoch = registry->epoch;
	uint8_t end = snapshot->next + REGISTRY_V1_RESCAN_PAGE;
	if(end < snapshot->next || end > snapshot->count) end = snapshot->count;
	for(uint8_t i = snapshot->next; i < end; i++)
		out_page->records[out_page->count++] = snapshot->records[i];
	if(end < snapshot->count) {
		if(cursor == 0) {
			registry_v1_cursor_t *stored = NULL;
			for(size_t i = 0; i < REGISTRY_V1_MAX_CURSORS; i++)
				if(!registry->cursors[i].occupied) { stored = &registry->cursors[i]; break; }
			if(!stored) return REGISTRY_V1_RESOURCE_EXHAUSTED;
			uint64_t identity, incarnation;
			if(!identity_allocate(registry, &registry->next_cursor_identity,
					&identity) || !incarnation_allocate(registry, &incarnation))
				return REGISTRY_V1_RESOURCE_EXHAUSTED;
			*stored = *snapshot;
			stored->identity = identity;
			stored->incarnation = incarnation;
			stored->expiry_ns = now_ns > UINT64_MAX - 5000000000ULL
				? UINT64_MAX : now_ns + 5000000000ULL;
			stored->occupied = true;
			snapshot = stored;
			cursor_slot = (int)(stored - registry->cursors);
			transaction->new_cursor = true;
		}
		out_page->next_cursor = snapshot->identity;
	}
	transaction->cursor_slot = cursor_slot < 0 ? UINT16_MAX : (uint16_t)cursor_slot;
	transaction->start = snapshot->next;
	transaction->end = end;
	transaction->cursor_incarnation = snapshot->incarnation;
	transaction->active = true;
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_rescan_commit(registry_v1_t *registry,
		registry_v1_rescan_tx_t *transaction) {
	if(!registry || !transaction || !transaction->active)
		return REGISTRY_V1_INVALID_ARGUMENT;
	if(!registry_enter(registry)) {
		registry_v1_rescan_abort(registry, transaction);
		return REGISTRY_V1_INTERNAL_ERROR;
	}
	if(transaction->cursor_slot != UINT16_MAX) {
		if(transaction->cursor_slot >= REGISTRY_V1_MAX_CURSORS)
			return REGISTRY_V1_INVALID_ARGUMENT;
		registry_v1_cursor_t *cursor =
			&registry->cursors[transaction->cursor_slot];
		if(!cursor->occupied || cursor->incarnation != transaction->cursor_incarnation
				|| cursor->next != transaction->start) {
			transaction->active = false;
			return REGISTRY_V1_STALE_GENERATION;
		}
		cursor->next = transaction->end;
		if(cursor->next == cursor->count) bytes_zero(cursor, sizeof(*cursor));
	}
	transaction->active = false;
	return REGISTRY_V1_OK;
}

void registry_v1_rescan_abort(registry_v1_t *registry,
		registry_v1_rescan_tx_t *transaction) {
	if(!transaction) return;
	if(registry && transaction->active && transaction->new_cursor
			&& transaction->cursor_slot < REGISTRY_V1_MAX_CURSORS) {
		registry_v1_cursor_t *cursor =
			&registry->cursors[transaction->cursor_slot];
		if(cursor->occupied
				&& cursor->incarnation == transaction->cursor_incarnation)
			bytes_zero(cursor, sizeof(*cursor));
	}
	transaction->active = false;
}

registry_v1_status_t registry_v1_rescan(registry_v1_t *registry,
		uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
		uint64_t cursor, uint64_t expected_epoch,
		registry_v1_rescan_page_t *out_page) {
	registry_v1_rescan_tx_t transaction;
	registry_v1_status_t status = registry_v1_rescan_prepare(registry, now_ns,
		client_identity, watch_identity, cursor, expected_epoch, &transaction,
		out_page);
	if(status != REGISTRY_V1_OK) return status;
	return registry_v1_rescan_commit(registry, &transaction);
}

registry_v1_status_t registry_v1_parse_publish_descriptor(
		const void *snapshot, size_t snapshot_size, registry_v1_key_t *out_key,
		uint16_t *out_major, uint16_t *out_minor,
		registry_v1_property_t out_properties[REGISTRY_V1_PROPERTY_MAX],
		uint8_t *out_property_count, uint64_t *out_provider_nonce,
		uint64_t *out_expected_generation) {
	if(!out_key || !out_major || !out_minor || !out_properties
			|| !out_property_count || !out_provider_nonce
			|| !out_expected_generation) return REGISTRY_V1_INVALID_ARGUMENT;
	const uint8_t *bytes;
	registry_v1_status_t status = descriptor_validate(snapshot, snapshot_size,
		192, &bytes);
	if(status != REGISTRY_V1_OK) return status;
	uint8_t property_count = bytes[17];
	if(read_u16(bytes + 18) == 0 || read_u16(bytes + 22) != 0
			|| read_u32(bytes + 136) == 0 || read_u32(bytes + 136) > 64
			|| read_u32(bytes + 140) == 0 || read_u32(bytes + 140) > 256
			|| read_u32(bytes + 144) == 0 || read_u32(bytes + 144) > 16384
			|| read_u32(bytes + 148) != 0 || read_u64(bytes + 152) == 0
			|| read_u32(bytes + 172) != 0
			|| !bytes_zeroed(bytes + 176, 16))
		return REGISTRY_V1_INVALID_ARGUMENT;
	status = parse_key(bytes + 40, bytes[16], bytes + 24, out_key);
	if(status != REGISTRY_V1_OK) return status;
	status = parse_properties(bytes, snapshot_size, 192, property_count,
		read_u32(bytes + 168), out_properties);
	if(status != REGISTRY_V1_OK) return status;
	*out_major = read_u16(bytes + 18);
	*out_minor = read_u16(bytes + 20);
	*out_property_count = property_count;
	*out_provider_nonce = read_u64(bytes + 152);
	*out_expected_generation = read_u64(bytes + 160);
	return REGISTRY_V1_OK;
}

static void descriptor_header_write(uint8_t *bytes, uint32_t size) {
	write_u32(bytes, size);
	write_u16(bytes + 4, REGISTRY_V1_DESCRIPTOR_VERSION);
}

static void serialize_properties(uint8_t *bytes, uint32_t offset,
		const registry_v1_property_t *properties, uint8_t count) {
	for(uint8_t i = 0; i < count; i++) {
		uint8_t *record = bytes + offset
			+ i * sizeof(registry_v1_property_record_t);
		record[0] = properties[i].key_length;
		record[1] = properties[i].value_length;
		bytes_copy(record + 4, properties[i].key, properties[i].key_length);
		bytes_copy(record + 28, properties[i].value,
			properties[i].value_length);
	}
}

registry_v1_status_t registry_v1_serialize_publish_descriptor(
		const registry_v1_key_t *key, uint16_t major, uint16_t minor,
		const registry_v1_property_t *properties, uint8_t property_count,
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
		return REGISTRY_V1_INVALID_ARGUMENT;
	size_t size = 192 + property_count * sizeof(registry_v1_property_record_t);
	if(out_capacity < size) return REGISTRY_V1_RESOURCE_EXHAUSTED;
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
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_parse_connect_descriptor(
		const void *snapshot, size_t snapshot_size, registry_v1_key_t *out_key,
		uint16_t *out_major, uint16_t *out_minimum_minor,
		registry_v1_property_t out_properties[REGISTRY_V1_PROPERTY_MAX],
		uint8_t *out_property_count, uint64_t *out_minimum_generation) {
	if(!out_key || !out_major || !out_minimum_minor || !out_properties
			|| !out_property_count || !out_minimum_generation)
		return REGISTRY_V1_INVALID_ARGUMENT;
	const uint8_t *bytes;
	registry_v1_status_t status = descriptor_validate(snapshot, snapshot_size,
		192, &bytes);
	if(status != REGISTRY_V1_OK) return status;
	uint8_t property_count = bytes[17];
	if(read_u16(bytes + 18) == 0 || read_u16(bytes + 22) != 0
			|| read_u64(bytes + 136) == 0 || read_u32(bytes + 148) != 0
			|| read_u64(bytes + 160) != 0 || read_u32(bytes + 172) != 0
			|| !bytes_zeroed(bytes + 176, 16))
		return REGISTRY_V1_INVALID_ARGUMENT;
	status = parse_key(bytes + 40, bytes[16], bytes + 24, out_key);
	if(status != REGISTRY_V1_OK) return status;
	status = parse_properties(bytes, snapshot_size, 192, property_count,
		read_u32(bytes + 168), out_properties);
	if(status != REGISTRY_V1_OK) return status;
	*out_major = read_u16(bytes + 18);
	*out_minimum_minor = read_u16(bytes + 20);
	*out_property_count = property_count;
	*out_minimum_generation = read_u64(bytes + 152);
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_serialize_connect_descriptor(
		const registry_v1_key_t *key, uint16_t major, uint16_t minimum_minor,
		const registry_v1_property_t *properties, uint8_t property_count,
		uint64_t requested_endpoint_rights, uint32_t requested_capability_flags,
		uint64_t minimum_generation, void *out_descriptor, size_t out_capacity,
		size_t *out_size) {
	if(!key_valid(key) || major == 0 || !properties_valid(properties,
			property_count) || requested_endpoint_rights == 0 || !out_descriptor
			|| ((uintptr_t)out_descriptor & 7) || !out_size)
		return REGISTRY_V1_INVALID_ARGUMENT;
	size_t size = 192 + property_count * sizeof(registry_v1_property_record_t);
	if(out_capacity < size) return REGISTRY_V1_RESOURCE_EXHAUSTED;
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
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_parse_watch_descriptor(
		const void *snapshot, size_t snapshot_size, registry_v1_key_t *out_filter,
		bool *out_interface_present, bool *out_include_existing) {
	if(!out_filter || !out_interface_present || !out_include_existing)
		return REGISTRY_V1_INVALID_ARGUMENT;
	const uint8_t *bytes;
	registry_v1_status_t status = descriptor_validate(snapshot, snapshot_size,
		160, &bytes);
	if(status != REGISTRY_V1_OK) return status;
	uint8_t prefix_length = bytes[16];
	uint8_t interface_present = bytes[17];
	uint32_t flags = read_u32(bytes + 132);
	if(prefix_length > REGISTRY_V1_NAME_MAX || interface_present > 1
			|| read_u16(bytes + 18) != 0
			|| flags & ~REGISTRY_V1_WATCH_INCLUDE_EXISTING
			|| !bytes_zeroed(bytes + 136, 24)
			|| !bytes_zeroed(bytes + 36 + prefix_length,
				REGISTRY_V1_NAME_MAX - prefix_length)
			|| (!interface_present && !bytes_zeroed(bytes + 20, 16)))
		return REGISTRY_V1_INVALID_ARGUMENT;
	bytes_zero(out_filter, sizeof(*out_filter));
	out_filter->name_length = prefix_length;
	bytes_copy(out_filter->name, bytes + 36, prefix_length);
	if(interface_present) {
		bytes_copy(out_filter->interface_id, bytes + 20, 16);
		if(bytes_zeroed(out_filter->interface_id, 16))
			return REGISTRY_V1_INVALID_ARGUMENT;
	}
	if(!prefix_valid(out_filter, interface_present != 0))
		return REGISTRY_V1_INVALID_ARGUMENT;
	*out_interface_present = interface_present != 0;
	*out_include_existing = flags & REGISTRY_V1_WATCH_INCLUDE_EXISTING;
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_serialize_watch_descriptor(
		const registry_v1_key_t *filter, bool interface_present,
		bool include_existing, void *out_descriptor, size_t out_capacity,
		size_t *out_size) {
	if(!prefix_valid(filter, interface_present) || !out_descriptor
			|| ((uintptr_t)out_descriptor & 7) || !out_size
			)
		return REGISTRY_V1_INVALID_ARGUMENT;
	if(out_capacity < 160) return REGISTRY_V1_RESOURCE_EXHAUSTED;
	uint8_t *bytes = out_descriptor;
	bytes_zero(bytes, 160);
	descriptor_header_write(bytes, 160);
	bytes[16] = filter->name_length;
	bytes[17] = interface_present;
	if(interface_present) bytes_copy(bytes + 20, filter->interface_id, 16);
	bytes_copy(bytes + 36, filter->name, filter->name_length);
	if(include_existing) write_u32(bytes + 132,
		REGISTRY_V1_WATCH_INCLUDE_EXISTING);
	*out_size = 160;
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_parse_rescan_descriptor(
		const void *snapshot, size_t snapshot_size, uint64_t *out_watch_identity,
		uint64_t *out_cursor, uint64_t *out_expected_epoch) {
	if(!out_watch_identity || !out_cursor || !out_expected_epoch)
		return REGISTRY_V1_INVALID_ARGUMENT;
	const uint8_t *bytes;
	registry_v1_status_t status = descriptor_validate(snapshot, snapshot_size,
		48, &bytes);
	if(status != REGISTRY_V1_OK) return status;
	if(read_u64(bytes + 16) == 0 || read_u64(bytes + 32) == 0
			|| read_u64(bytes + 40) != 0) return REGISTRY_V1_INVALID_ARGUMENT;
	*out_watch_identity = read_u64(bytes + 16);
	*out_cursor = read_u64(bytes + 24);
	*out_expected_epoch = read_u64(bytes + 32);
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_serialize_rescan_descriptor(
		uint64_t watch_identity, uint64_t cursor, uint64_t expected_epoch,
		void *out_descriptor, size_t out_capacity, size_t *out_size) {
	if(!watch_identity || !expected_epoch || !out_descriptor
			|| ((uintptr_t)out_descriptor & 7) || !out_size)
		return REGISTRY_V1_INVALID_ARGUMENT;
	if(out_capacity < 48) return REGISTRY_V1_RESOURCE_EXHAUSTED;
	uint8_t *bytes = out_descriptor;
	bytes_zero(bytes, 48);
	descriptor_header_write(bytes, 48);
	write_u64(bytes + 16, watch_identity);
	write_u64(bytes + 24, cursor);
	write_u64(bytes + 32, expected_epoch);
	*out_size = 48;
	return REGISTRY_V1_OK;
}

static void message_header_write(uint8_t *bytes, uint16_t opcode,
		uint32_t size, uint64_t request_id) {
	write_u32(bytes, REGISTRY_V1_MAGIC);
	write_u16(bytes + 4, REGISTRY_V1_PROTOCOL_VERSION);
	write_u16(bytes + 6, opcode);
	write_u32(bytes + 8, size);
	write_u32(bytes + 12, 0);
	write_u64(bytes + 16, request_id);
	write_u64(bytes + 24, 0);
}

static void reply_begin(registry_v1_dispatch_output_t *out, uint16_t opcode,
		uint32_t size, uint64_t request_id, registry_v1_status_t status) {
	bytes_zero(out, sizeof(*out));
	out->inline_size = size;
	out->status = status;
	out->opcode = opcode;
	message_header_write(out->inline_bytes, opcode, size, request_id);
	write_u32(out->inline_bytes + 32, status);
}

registry_v1_status_t registry_v1_serialize_watch_event(
		const registry_v1_event_t *event, uint64_t request_id,
		uint8_t out_inline[REGISTRY_V1_INLINE_MAX], uint32_t *out_size) {
	if(!event || !out_inline || !out_size
			|| event->type < REGISTRY_V1_EVENT_ADDED
			|| event->type > REGISTRY_V1_EVENT_OVERFLOW)
		return REGISTRY_V1_INVALID_ARGUMENT;
	bytes_zero(out_inline, REGISTRY_V1_INLINE_MAX);
	message_header_write(out_inline, REGISTRY_V1_WATCH_EVENT, 176, request_id);
	write_u16(out_inline + 32, event->type);
	if(event->type == REGISTRY_V1_EVENT_REMOVED)
		write_u16(out_inline + 34, event->remove_reason);
	if(event->type != REGISTRY_V1_EVENT_OVERFLOW) {
		if(!key_valid(&event->key) || event->major == 0)
			return REGISTRY_V1_INVALID_ARGUMENT;
		out_inline[36] = event->key.name_length;
		write_u16(out_inline + 38, event->major);
		write_u16(out_inline + 40, event->minor);
		bytes_copy(out_inline + 44, event->key.interface_id, 16);
		bytes_copy(out_inline + 60, event->key.name, event->key.name_length);
		write_u64(out_inline + 160, event->generation);
	}
	write_u64(out_inline + 168, event->sequence);
	*out_size = 176;
	return REGISTRY_V1_OK;
}

static registry_v1_status_t message_validate(const void *inline_message,
		size_t inline_size, registry_v1_message_header_t *out_header) {
	if(!inline_message || !out_header || inline_size < 32
			|| inline_size > REGISTRY_V1_INLINE_MAX) return REGISTRY_V1_INVALID_ARGUMENT;
	const uint8_t *bytes = inline_message;
	out_header->magic = read_u32(bytes);
	out_header->version = read_u16(bytes + 4);
	out_header->opcode = read_u16(bytes + 6);
	out_header->size = read_u32(bytes + 8);
	out_header->flags = read_u32(bytes + 12);
	out_header->request_id = read_u64(bytes + 16);
	out_header->descriptor_handle = read_u64(bytes + 24);
	if(out_header->magic != REGISTRY_V1_MAGIC
			|| out_header->version != REGISTRY_V1_PROTOCOL_VERSION
			|| out_header->size != inline_size || out_header->flags != 0)
		return REGISTRY_V1_INVALID_ARGUMENT;
	return REGISTRY_V1_OK;
}

registry_v1_status_t registry_v1_dispatch(registry_v1_t *registry,
		uint64_t enrollment_identity, const void *inline_message,
		size_t inline_size, const void *descriptor_snapshot,
		size_t descriptor_size, const registry_v1_dispatch_completion_t *completion,
		registry_v1_dispatch_output_t *out) {
	if(!registry || !out) return REGISTRY_V1_INVALID_ARGUMENT;
	registry_v1_message_header_t header;
	registry_v1_status_t status = message_validate(inline_message, inline_size,
		&header);
	uint64_t request_id = status == REGISTRY_V1_OK ? header.request_id : 0;
	uint16_t reply_opcode = status == REGISTRY_V1_OK
		? (header.opcode == REGISTRY_V1_PUBLISH ? REGISTRY_V1_PUBLISH_REPLY
		: header.opcode == REGISTRY_V1_UNPUBLISH ? REGISTRY_V1_UNPUBLISH_REPLY
		: header.opcode == REGISTRY_V1_CONNECT ? REGISTRY_V1_CONNECT_REPLY
		: header.opcode == REGISTRY_V1_WATCH_CREATE ? REGISTRY_V1_WATCH_REPLY
		: header.opcode == REGISTRY_V1_RESCAN ? REGISTRY_V1_RESCAN_REPLY : 0) : 0;
	if(status != REGISTRY_V1_OK) {
		reply_begin(out, reply_opcode, 40, request_id, status);
		return status;
	}
	if(!registry_enter(registry)) {
		reply_begin(out, reply_opcode, 40, request_id,
			REGISTRY_V1_INTERNAL_ERROR);
		return REGISTRY_V1_INTERNAL_ERROR;
	}
	if(!enrollment_find(registry, enrollment_identity)) {
		reply_begin(out, reply_opcode, 40, request_id,
			REGISTRY_V1_NOT_AUTHORIZED);
		return REGISTRY_V1_NOT_AUTHORIZED;
	}
	if(reply_opcode == 0) {
		reply_begin(out, header.opcode, 40, request_id,
			REGISTRY_V1_NOT_SUPPORTED);
		return REGISTRY_V1_NOT_SUPPORTED;
	}
	bool needs_descriptor = header.opcode != REGISTRY_V1_UNPUBLISH;
	if((needs_descriptor && (header.descriptor_handle == 0
				|| !descriptor_snapshot || descriptor_size == 0))
			|| (!needs_descriptor && (header.descriptor_handle != 0
				|| descriptor_snapshot || descriptor_size != 0))) {
		reply_begin(out, reply_opcode, 40, request_id,
			REGISTRY_V1_INVALID_ARGUMENT);
		return REGISTRY_V1_INVALID_ARGUMENT;
	}
	out->close_descriptor = needs_descriptor;
	const registry_v1_dispatch_completion_t empty_completion = {0};
	if(!completion) completion = &empty_completion;

	if(header.opcode == REGISTRY_V1_PUBLISH) {
		registry_v1_key_t key;
		registry_v1_property_t properties[REGISTRY_V1_PROPERTY_MAX];
		uint8_t count;
		uint16_t major, minor;
		uint64_t nonce, expected;
		status = registry_v1_parse_publish_descriptor(descriptor_snapshot,
			descriptor_size, &key, &major, &minor, properties, &count, &nonce,
			&expected);
		registry_v1_publish_tx_t transaction;
		if(status == REGISTRY_V1_OK)
			status = registry_v1_publish_prepare_properties(registry,
				enrollment_identity, &key, major, minor, properties, count, nonce,
				expected, &transaction);
		uint64_t generation = 0;
		if(status == REGISTRY_V1_OK) {
			if(!completion->listener_handle || !completion->lease_handle) {
				registry_v1_publish_abort(registry, &transaction);
				status = REGISTRY_V1_RESOURCE_EXHAUSTED;
			} else {
				status = registry_v1_publish_commit(registry, &transaction,
					completion->listener_handle, completion->lease_handle, &generation);
				if(status != REGISTRY_V1_OK)
					registry_v1_publish_abort(registry, &transaction);
			}
		}
		reply_begin(out, reply_opcode, 72, request_id, status);
		if(status == REGISTRY_V1_OK) {
			write_u64(out->inline_bytes + 40, generation);
			write_u64(out->inline_bytes + 48, registry->epoch);
			write_u64(out->inline_bytes + 56, completion->listener_handle);
			write_u64(out->inline_bytes + 64, completion->lease_handle);
		}
		out->close_descriptor = true;
		return status;
	}

	if(header.opcode == REGISTRY_V1_UNPUBLISH) {
		if(inline_size != sizeof(registry_v1_unpublish_request_t))
			status = REGISTRY_V1_INVALID_ARGUMENT;
		else {
			const uint8_t *bytes = inline_message;
			registry_v1_key_t key;
			if(!bytes_zeroed(bytes + 33, 7)) status = REGISTRY_V1_INVALID_ARGUMENT;
			else status = parse_key(bytes + 56, bytes[32], bytes + 40, &key);
			if(status == REGISTRY_V1_OK)
				status = registry_v1_unpublish(registry, enrollment_identity, &key,
					read_u64(bytes + 152), 1);
		}
		reply_begin(out, reply_opcode, 40, request_id, status);
		return status;
	}

	if(header.opcode == REGISTRY_V1_CONNECT) {
		registry_v1_key_t key;
		registry_v1_property_t properties[REGISTRY_V1_PROPERTY_MAX];
		uint8_t count;
		uint16_t major, minor;
		uint64_t minimum_generation;
		status = registry_v1_parse_connect_descriptor(descriptor_snapshot,
			descriptor_size, &key, &major, &minor, properties, &count,
			&minimum_generation);
		registry_v1_connect_tx_t transaction = {0};
		if(status == REGISTRY_V1_OK)
			status = registry_v1_connect_prepare_properties(registry,
				enrollment_identity, &key, major, minor, properties, count,
				minimum_generation, &transaction);
		if(status == REGISTRY_V1_OK) {
			const uint8_t *connect_bytes = descriptor_snapshot;
			transaction.actual_rights = read_u64(connect_bytes + 136);
			transaction.actual_flags = read_u32(connect_bytes + 144);
		}
		uint64_t handle = 0, generation = 0;
		if(status == REGISTRY_V1_OK) {
			if(!completion->installed_client_handle) {
				registry_v1_connect_abort(registry, &transaction);
				status = REGISTRY_V1_RESOURCE_EXHAUSTED;
			} else status = registry_v1_connect_commit(registry, &transaction,
				completion->installed_client_handle, &handle, &generation);
		}
		reply_begin(out, reply_opcode, 72, request_id, status);
		out->actual_major = transaction.selected_major;
		out->actual_minor = transaction.selected_minor;
		out->actual_endpoint_rights = transaction.actual_rights;
		out->actual_capability_flags = transaction.actual_flags;
		if(status == REGISTRY_V1_PROVIDER_DEAD
				|| status == REGISTRY_V1_STALE_GENERATION
				|| status == REGISTRY_V1_INTERNAL_ERROR) {
			out->rollback_required = completion->installed_client_handle != 0;
			out->rollback_handle = completion->installed_client_handle;
		}
		if(status == REGISTRY_V1_OK) {
			write_u64(out->inline_bytes + 40, handle);
			write_u64(out->inline_bytes + 48, generation);
			write_u64(out->inline_bytes + 56, registry->epoch);
			write_u16(out->inline_bytes + 64, transaction.selected_major);
			write_u16(out->inline_bytes + 66, transaction.selected_minor);
		}
		out->close_descriptor = true;
		return status;
	}

	if(header.opcode == REGISTRY_V1_WATCH_CREATE) {
		registry_v1_key_t filter;
		bool interface_present, include_existing;
		status = registry_v1_parse_watch_descriptor(descriptor_snapshot,
			descriptor_size, &filter, &interface_present, &include_existing);
		uint64_t watch_identity = 0;
		if(status == REGISTRY_V1_OK && !completion->watch_endpoint_handle)
			status = REGISTRY_V1_RESOURCE_EXHAUSTED;
		if(status == REGISTRY_V1_OK)
			status = registry_v1_watch_create(registry, enrollment_identity,
				&filter, interface_present, completion->watch_endpoint_handle,
				include_existing, &watch_identity);
		reply_begin(out, reply_opcode, 72, request_id, status);
		if(status == REGISTRY_V1_OK) {
			write_u64(out->inline_bytes + 40, watch_identity);
			write_u64(out->inline_bytes + 48, completion->watch_endpoint_handle);
			write_u64(out->inline_bytes + 56, registry->sequence);
			write_u64(out->inline_bytes + 64, registry->epoch);
		}
		out->close_descriptor = true;
		return status;
	}

	uint64_t watch_identity, cursor, expected_epoch;
	status = registry_v1_parse_rescan_descriptor(descriptor_snapshot,
		descriptor_size, &watch_identity, &cursor, &expected_epoch);
	registry_v1_rescan_page_t page;
	registry_v1_rescan_tx_t transaction;
	if(status == REGISTRY_V1_OK)
		status = registry_v1_rescan_prepare(registry, completion->now_ns,
			enrollment_identity, watch_identity, cursor, expected_epoch,
			&transaction, &page);
	if(status == REGISTRY_V1_OK && page.count != 0
			&& (!completion->result_slice_handle
				|| !completion->result_slice_delivered)) {
		registry_v1_rescan_abort(registry, &transaction);
		status = REGISTRY_V1_RESOURCE_EXHAUSTED;
	}
	if(status == REGISTRY_V1_OK) {
		status = registry_v1_rescan_commit(registry, &transaction);
	}
	reply_begin(out, reply_opcode, 88, request_id, status);
	if(status != REGISTRY_V1_OK && completion->result_slice_handle) {
		out->rollback_required = true;
		out->rollback_handle = completion->result_slice_handle;
	}
	if(status == REGISTRY_V1_OK) {
		write_u64(out->inline_bytes + 40, page.snapshot_sequence);
		write_u64(out->inline_bytes + 48, page.next_cursor);
		write_u64(out->inline_bytes + 56,
			page.count ? completion->result_slice_handle : 0);
		write_u32(out->inline_bytes + 64, page.count);
		write_u32(out->inline_bytes + 68, REGISTRY_V1_SNAPSHOT_RECORD_STRIDE);
		write_u64(out->inline_bytes + 72, registry->epoch);
	}
	out->close_descriptor = true;
	return status;
}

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

void supervisor_v1_init(supervisor_v1_t *supervisor, uint32_t restart_budget,
		uint64_t base_backoff_ns, uint64_t maximum_backoff_ns) {
	if(!supervisor) return;
	*supervisor = (supervisor_v1_t) {
		.restart_budget = restart_budget,
		.base_backoff_ns = base_backoff_ns,
		.maximum_backoff_ns = maximum_backoff_ns,
	};
}

bool supervisor_v1_record_failure(supervisor_v1_t *supervisor,
		uint64_t now_ns, uint64_t *out_restart_ns) {
	if(!supervisor || supervisor->attempts >= supervisor->restart_budget) {
		if(supervisor) supervisor->exhausted = true;
		return false;
	}
	uint64_t delay = supervisor->base_backoff_ns;
	for(uint32_t i = 0; i < supervisor->attempts; i++) {
		if(delay >= supervisor->maximum_backoff_ns
				|| delay > supervisor->maximum_backoff_ns - delay) {
			delay = supervisor->maximum_backoff_ns;
			break;
		}
		delay *= 2;
	}
	if(delay > supervisor->maximum_backoff_ns) delay = supervisor->maximum_backoff_ns;
	supervisor->attempts++;
	if(__builtin_add_overflow(now_ns, delay, &supervisor->next_restart_ns))
		supervisor->next_restart_ns = UINT64_MAX;
	if(out_restart_ns) *out_restart_ns = supervisor->next_restart_ns;
	return true;
}

void supervisor_v1_record_stable(supervisor_v1_t *supervisor) {
	if(!supervisor) return;
	supervisor->attempts = 0;
	supervisor->next_restart_ns = 0;
	supervisor->exhausted = false;
}
