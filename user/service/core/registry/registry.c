#include <service/experimental/registry.h>

#include "registry_internal.h"

void registry_init(registry_t *registry, uint64_t epoch) {
	if(!registry) return;
	bytes_zero(registry, sizeof(*registry));
	registry->epoch = epoch ? epoch : 1;
	registry->next_watch_identity = 1;
	registry->next_cursor_identity = 1;
	registry->next_incarnation = 1;
}

void registry_set_owner_assert(registry_t *registry,
		registry_owner_assert_fn owner_assert, void *context) {
	if(!registry) return;
	registry->owner_assert = owner_assert;
	registry->owner_assert_context = context;
}

registry_status_t registry_enroll_with_contract(registry_t *registry,
		const zero_experimental_contract_identity_t *contract_identity,
		uint64_t identity, uint64_t install_capability, uint64_t control_endpoint,
		uint32_t policy_class, bool provider) {
	if(!registry || !identity || !install_capability || !control_endpoint)
		return REGISTRY_INVALID_ARGUMENT;
	if(contract_identity && !zero_contract_identity_valid(contract_identity))
		return REGISTRY_INVALID_ARGUMENT;
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	if(enrollment_find(registry, identity)) return REGISTRY_ALREADY_EXISTS;
	for(size_t i = 0; i < REGISTRY_MAX_ENROLLMENTS; i++) {
		if(registry->enrollments[i].occupied) continue;
		registry->enrollments[i] = (registry_enrollment_t) {
			.contract_identity = contract_identity
				? *contract_identity : (zero_experimental_contract_identity_t) {0},
			.identity = identity,
			.install_capability = install_capability,
			.control_endpoint = control_endpoint,
			.policy_class = policy_class,
			.provider = provider,
			.occupied = true,
		};
		return REGISTRY_OK;
	}
	return REGISTRY_RESOURCE_EXHAUSTED;
}

#ifdef ZERO_HOST_TEST
registry_status_t registry_enroll(registry_t *registry,
		uint64_t identity, uint64_t install_capability, uint64_t control_endpoint,
		uint32_t policy_class, bool provider) {
	return registry_enroll_with_contract(registry, NULL, identity,
		install_capability, control_endpoint, policy_class, provider);
}
#endif

registry_status_t registry_unenroll(registry_t *registry,
		uint64_t identity, uint16_t publication_reason,
		registry_unenroll_result_t *out_result) {
	if(!registry || !identity || !out_result) return REGISTRY_INVALID_ARGUMENT;
	bytes_zero(out_result, sizeof(*out_result));
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	registry_enrollment_t *enrollment = enrollment_find(registry, identity);
	if(!enrollment) return REGISTRY_NOT_FOUND;
	uint64_t live_publications = 0;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		if(registry->publications[i].provider_identity == identity
				&& registry->publications[i].state == REGISTRY_PUBLICATION_LIVE)
			live_publications++;
	if(live_publications > UINT64_MAX - registry->sequence) {
		registry->failed = true;
		return REGISTRY_RESOURCE_EXHAUSTED;
	}
	out_result->install_capability_handle = enrollment->install_capability;
	out_result->control_endpoint_handle = enrollment->control_endpoint;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_publication_t *publication = &registry->publications[i];
		if(publication->provider_identity != identity
				|| publication->state == REGISTRY_PUBLICATION_FREE) continue;
		registry_publication_cleanup_t *cleanup =
			&out_result->publications[out_result->publication_count++];
		cleanup->listener_source_handle = publication->listener;
		cleanup->lease_source_handle = publication->lease;
		if(publication->state == REGISTRY_PUBLICATION_LIVE) {
			publication->state = REGISTRY_PUBLICATION_REMOVING;
			publication->sequence = ++registry->sequence;
			emit_event(registry, publication, REGISTRY_EVENT_REMOVED,
				publication_reason);
		}
		if(publication->state == REGISTRY_PUBLICATION_PREPARED) {
			int floor_slot = generation_slot(registry, &publication->key, false);
			if(floor_slot >= 0 && registry->generation_floor[floor_slot] == 0) {
				registry->generation_key_used[floor_slot] = false;
				bytes_zero(&registry->generation_keys[floor_slot],
					sizeof(registry->generation_keys[floor_slot]));
			}
		}
		bytes_zero(publication, sizeof(*publication));
	}
	for(size_t i = 0; i < REGISTRY_MAX_WATCHES; i++) {
		registry_watch_t *watch = &registry->watches[i];
		if(!watch->occupied || watch->client_identity != identity) continue;
		out_result->watch_send_handles[out_result->watch_count++] =
			watch->event_endpoint;
		uint64_t watch_identity = watch->identity;
		bytes_zero(watch, sizeof(*watch));
		for(size_t c = 0; c < REGISTRY_MAX_CURSORS; c++)
			if(registry->cursors[c].occupied
					&& registry->cursors[c].watch_identity == watch_identity)
				bytes_zero(&registry->cursors[c], sizeof(registry->cursors[c]));
	}
	bytes_zero(enrollment, sizeof(*enrollment));
	return REGISTRY_OK;
}

registry_status_t registry_publish_prepare(registry_t *registry,
		uint64_t provider_identity, const registry_key_t *key, uint16_t major,
		uint16_t minor, uint64_t provider_nonce, uint64_t expected_generation,
		registry_publish_tx_t *transaction) {
	return registry_publish_prepare_properties(registry, provider_identity,
		key, major, minor, NULL, 0, provider_nonce, expected_generation,
		transaction);
}

registry_status_t registry_publish_prepare_properties(
		registry_t *registry, uint64_t provider_identity,
		const registry_key_t *key, uint16_t major, uint16_t minor,
		const registry_property_t *properties, uint8_t property_count,
		uint64_t provider_nonce, uint64_t expected_generation,
		registry_publish_tx_t *transaction) {
	if(!registry || !transaction || !key_valid(key) || major == 0
			|| !properties_valid(properties, property_count)
			|| provider_nonce == 0) return REGISTRY_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	registry_enrollment_t *provider = enrollment_find(registry,
		provider_identity);
	if(!provider || !provider->provider) return REGISTRY_NOT_AUTHORIZED;
	int free_slot = -1;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		if(registry->publications[i].state == REGISTRY_PUBLICATION_FREE) {
			if(free_slot < 0) free_slot = (int)i;
			continue;
		}
		if(key_equal(&registry->publications[i].key, key))
			return REGISTRY_ALREADY_EXISTS;
	}
	if(free_slot < 0) return REGISTRY_RESOURCE_EXHAUSTED;
	int floor_slot = generation_slot(registry, key, false);
	uint64_t floor = floor_slot < 0 ? 0 : registry->generation_floor[floor_slot];
	if(expected_generation != floor) return REGISTRY_STALE_GENERATION;
	if(floor == UINT64_MAX) {
		registry->failed = true;
		return REGISTRY_RESOURCE_EXHAUSTED;
	}
	if(registry->sequence == UINT64_MAX) {
		registry->failed = true;
		return REGISTRY_RESOURCE_EXHAUSTED;
	}
	uint64_t incarnation;
	if(!incarnation_allocate(registry, &incarnation))
		return REGISTRY_RESOURCE_EXHAUSTED;
	if(floor_slot < 0) {
		floor_slot = generation_slot(registry, key, true);
		if(floor_slot < 0) return REGISTRY_RESOURCE_EXHAUSTED;
	}
	registry->publications[free_slot] = (registry_publication_t) {
		.contract_identity = provider->contract_identity,
		.key = *key,
		.provider_identity = provider_identity,
		.provider_nonce = provider_nonce,
		.generation = floor + 1,
		.incarnation = incarnation,
		.major = major,
		.minor = minor,
		.property_count = property_count,
		.state = REGISTRY_PUBLICATION_PREPARED,
	};
	for(uint8_t i = 0; i < property_count; i++)
		registry->publications[free_slot].properties[i] = properties[i];
	*transaction = (registry_publish_tx_t) {
		.contract_identity = provider->contract_identity,
		.slot = (uint16_t)free_slot,
		.provider_identity = provider_identity,
		.generation = floor + 1,
		.incarnation = incarnation,
		.active = true,
	};
	return REGISTRY_OK;
}

registry_status_t registry_publish_commit(registry_t *registry,
		registry_publish_tx_t *transaction, uint64_t listener, uint64_t lease,
		uint64_t *out_generation) {
	if(!registry || !transaction || !transaction->active
			|| transaction->slot >= REGISTRY_MAX_PUBLICATIONS)
		return REGISTRY_INVALID_ARGUMENT;
	if(!listener || !lease) {
		registry_publish_abort(registry, transaction);
		return REGISTRY_INVALID_ARGUMENT;
	}
	if(!registry_enter(registry)) {
		registry_publish_abort(registry, transaction);
		return REGISTRY_INTERNAL_ERROR;
	}
	registry_publication_t *publication =
		&registry->publications[transaction->slot];
	registry_enrollment_t *provider = enrollment_find(registry,
		transaction->provider_identity);
	/* 两侧identity都无效时视为匹配。这条分支只服务host测试的registry_enroll入口；生产只能经
	 * _with_contract登记有效identity，因此生产上它恒为false。保留为显式语义，而不依赖
	 * "两个全零identity在immutable_equal下恰好相等"这一巧合。 */
	bool legacy_contract = !zero_contract_identity_valid(
		&transaction->contract_identity)
		&& provider && !zero_contract_identity_valid(&provider->contract_identity);
	if(!provider || (!legacy_contract
			&& !zero_contract_identity_immutable_equal(
				&provider->contract_identity, &transaction->contract_identity))) {
		registry_publish_abort(registry, transaction);
		return REGISTRY_STALE_GENERATION;
	}
	if(!legacy_contract && !zero_contract_identity_immutable_equal(
			&publication->contract_identity, &transaction->contract_identity)) {
		registry_publish_abort(registry, transaction);
		return REGISTRY_STALE_GENERATION;
	}
	if(publication->state != REGISTRY_PUBLICATION_PREPARED
			|| publication->provider_identity != transaction->provider_identity
			|| publication->generation != transaction->generation
			|| publication->incarnation != transaction->incarnation) {
		transaction->active = false;
		return REGISTRY_STALE_GENERATION;
	}
	int floor_slot = generation_slot(registry, &publication->key, false);
	if(floor_slot < 0) {
		registry->failed = true;
		registry_publish_abort(registry, transaction);
		return REGISTRY_RESOURCE_EXHAUSTED;
	}
	publication->listener = listener;
	publication->lease = lease;
	publication->state = REGISTRY_PUBLICATION_LIVE;
	publication->sequence = ++registry->sequence;
	registry->generation_floor[floor_slot] = publication->generation;
	transaction->active = false;
	if(out_generation) *out_generation = publication->generation;
	emit_event(registry, publication, REGISTRY_EVENT_ADDED, 0);
	return REGISTRY_OK;
}

void registry_publish_abort(registry_t *registry,
		registry_publish_tx_t *transaction) {
	if(!registry || !transaction || !transaction->active
			|| transaction->slot >= REGISTRY_MAX_PUBLICATIONS) return;
	registry_publication_t *publication =
		&registry->publications[transaction->slot];
	if(publication->state == REGISTRY_PUBLICATION_PREPARED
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

static registry_status_t remove_publication(registry_t *registry,
		registry_publication_t *publication, uint16_t reason) {
	if(registry->sequence == UINT64_MAX) {
		registry->failed = true;
		return REGISTRY_RESOURCE_EXHAUSTED;
	}
	publication->state = REGISTRY_PUBLICATION_REMOVING;
	publication->sequence = ++registry->sequence;
	emit_event(registry, publication, REGISTRY_EVENT_REMOVED, reason);
	bytes_zero(publication, sizeof(*publication));
	return REGISTRY_OK;
}

registry_status_t registry_unpublish(registry_t *registry,
		uint64_t provider_identity, const registry_key_t *key,
		uint64_t generation, uint16_t reason) {
	return registry_unpublish_collect(registry, provider_identity, key,
		generation, reason, NULL);
}

registry_status_t registry_unpublish_collect(registry_t *registry,
		uint64_t provider_identity, const registry_key_t *key,
		uint64_t generation, uint16_t reason,
		registry_publication_cleanup_t *out_cleanup) {
	if(!registry || !key_valid(key)) return REGISTRY_INVALID_ARGUMENT;
	if(out_cleanup) bytes_zero(out_cleanup, sizeof(*out_cleanup));
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_publication_t *publication = &registry->publications[i];
		if(publication->state != REGISTRY_PUBLICATION_LIVE
				|| !key_equal(&publication->key, key)) continue;
		if(publication->provider_identity != provider_identity)
			return REGISTRY_NOT_AUTHORIZED;
		if(publication->generation != generation)
			return REGISTRY_STALE_GENERATION;
		if(out_cleanup) {
			out_cleanup->listener_source_handle = publication->listener;
			out_cleanup->lease_source_handle = publication->lease;
		}
		return remove_publication(registry, publication, reason);
	}
	return REGISTRY_NOT_FOUND;
}

registry_status_t registry_unpublish_prepare(registry_t *registry,
		uint64_t provider_identity, const registry_key_t *key,
		uint64_t generation, uint16_t reason,
		registry_unpublish_tx_t *transaction,
		registry_publication_cleanup_t *out_cleanup) {
	if(!registry || !key_valid(key) || !transaction)
		return REGISTRY_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	if(out_cleanup) bytes_zero(out_cleanup, sizeof(*out_cleanup));
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_publication_t *publication = &registry->publications[i];
		if(publication->state != REGISTRY_PUBLICATION_LIVE
				|| !key_equal(&publication->key, key)) continue;
		if(publication->provider_identity != provider_identity)
			return REGISTRY_NOT_AUTHORIZED;
		if(publication->generation != generation)
			return REGISTRY_STALE_GENERATION;
		if(out_cleanup) {
			out_cleanup->listener_source_handle = publication->listener;
			out_cleanup->lease_source_handle = publication->lease;
		}
		*transaction = (registry_unpublish_tx_t) {
			.slot = (uint16_t)i,
			.reason = reason,
			.provider_identity = provider_identity,
			.generation = generation,
			.publication_incarnation = publication->incarnation,
			.active = true,
		};
		return REGISTRY_OK;
	}
	return REGISTRY_NOT_FOUND;
}

registry_status_t registry_unpublish_commit(registry_t *registry,
		registry_unpublish_tx_t *transaction) {
	if(!registry || !transaction || !transaction->active
			|| transaction->slot >= REGISTRY_MAX_PUBLICATIONS)
		return REGISTRY_INVALID_ARGUMENT;
	if(!registry_enter(registry)) {
		transaction->active = false;
		return REGISTRY_INTERNAL_ERROR;
	}
	registry_publication_t *publication =
		&registry->publications[transaction->slot];
	if(publication->state != REGISTRY_PUBLICATION_LIVE
			|| publication->provider_identity != transaction->provider_identity
			|| publication->generation != transaction->generation
			|| publication->incarnation != transaction->publication_incarnation) {
		transaction->active = false;
		return REGISTRY_STALE_GENERATION;
	}
	transaction->active = false;
	return remove_publication(registry, publication, transaction->reason);
}

void registry_unpublish_abort(registry_t *registry,
		registry_unpublish_tx_t *transaction) {
	(void)registry;
	if(transaction) transaction->active = false;
}

void registry_provider_dead(registry_t *registry,
		uint64_t provider_identity, uint16_t reason) {
	registry_publication_cleanup_t cleanup[REGISTRY_MAX_PUBLICATIONS];
	uint8_t count;
	(void)registry_provider_dead_collect(registry, provider_identity, reason,
		cleanup, &count);
}

registry_status_t registry_provider_dead_collect(registry_t *registry,
		uint64_t provider_identity, uint16_t reason,
		registry_publication_cleanup_t out_cleanup[REGISTRY_MAX_PUBLICATIONS],
		uint8_t *out_count) {
	if(!registry || !out_cleanup || !out_count)
		return REGISTRY_INVALID_ARGUMENT;
	*out_count = 0;
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	uint64_t count = 0;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		if(registry->publications[i].state == REGISTRY_PUBLICATION_LIVE
				&& registry->publications[i].provider_identity == provider_identity)
			count++;
	if(count > UINT64_MAX - registry->sequence) {
		registry->failed = true;
		return REGISTRY_RESOURCE_EXHAUSTED;
	}
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_publication_t *publication = &registry->publications[i];
		if(publication->state != REGISTRY_PUBLICATION_LIVE
				|| publication->provider_identity != provider_identity) continue;
		out_cleanup[*out_count] = (registry_publication_cleanup_t) {
			.listener_source_handle = publication->listener,
			.lease_source_handle = publication->lease,
		};
		(*out_count)++;
		(void)remove_publication(registry, publication, reason);
	}
	return REGISTRY_OK;
}

registry_status_t registry_connect_prepare(registry_t *registry,
		uint64_t client_identity, const registry_key_t *key, uint16_t major,
		uint16_t minimum_minor, uint64_t minimum_generation,
		registry_connect_tx_t *transaction) {
	return registry_connect_prepare_properties(registry, client_identity,
		key, major, minimum_minor, NULL, 0, minimum_generation, transaction);
}

registry_status_t registry_connect_prepare_properties(
		registry_t *registry, uint64_t client_identity,
		const registry_key_t *key, uint16_t major, uint16_t minimum_minor,
		const registry_property_t *properties, uint8_t property_count,
		uint64_t minimum_generation, registry_connect_tx_t *transaction) {
	if(!registry || !transaction || !key_valid(key) || major == 0
			|| !properties_valid(properties, property_count))
		return REGISTRY_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	if(!enrollment_find(registry, client_identity))
		return REGISTRY_NOT_AUTHORIZED;
	int transaction_slot = -1;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		if(registry->connect_incarnations[i] == 0) {
			transaction_slot = (int)i;
			break;
		}
	if(transaction_slot < 0) return REGISTRY_RESOURCE_EXHAUSTED;
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_publication_t *publication = &registry->publications[i];
		if(publication->state != REGISTRY_PUBLICATION_LIVE
				|| !key_equal(&publication->key, key)) continue;
		if(publication->major != major || publication->minor < minimum_minor)
			return REGISTRY_NOT_FOUND;
		if(!properties_match(publication, properties, property_count))
			return REGISTRY_NOT_FOUND;
		if(publication->generation < minimum_generation)
			return REGISTRY_STALE_GENERATION;
		uint64_t incarnation;
		if(!incarnation_allocate(registry, &incarnation))
			return REGISTRY_RESOURCE_EXHAUSTED;
		registry->connect_incarnations[transaction_slot] = incarnation;
		*transaction = (registry_connect_tx_t) {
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
		return REGISTRY_OK;
	}
	return REGISTRY_NOT_FOUND;
}

registry_status_t registry_connect_commit(registry_t *registry,
		registry_connect_tx_t *transaction, uint64_t installed_handle,
		uint64_t *out_handle, uint64_t *out_generation) {
	if(!registry || !transaction || !transaction->active || !installed_handle
			|| transaction->slot >= REGISTRY_MAX_PUBLICATIONS
			|| transaction->transaction_slot >= REGISTRY_MAX_PUBLICATIONS)
		return REGISTRY_INVALID_ARGUMENT;
	if(!registry_enter(registry)) {
		registry_connect_abort(registry, transaction);
		return REGISTRY_INTERNAL_ERROR;
	}
	if(registry->connect_incarnations[transaction->transaction_slot]
			!= transaction->incarnation) {
		transaction->active = false;
		return REGISTRY_STALE_GENERATION;
	}
	registry_publication_t *publication =
		&registry->publications[transaction->slot];
	if(publication->state != REGISTRY_PUBLICATION_LIVE) {
		registry_connect_abort(registry, transaction);
		return REGISTRY_PROVIDER_DEAD;
	}
	if(publication->generation != transaction->generation
			|| publication->listener != transaction->listener
			|| publication->incarnation != transaction->publication_incarnation) {
		registry_connect_abort(registry, transaction);
		return REGISTRY_STALE_GENERATION;
	}
	registry_connect_abort(registry, transaction);
	if(out_handle) *out_handle = installed_handle;
	if(out_generation) *out_generation = publication->generation;
	return REGISTRY_OK;
}

void registry_connect_abort(registry_t *registry,
		registry_connect_tx_t *transaction) {
	if(!transaction) return;
	if(registry && transaction->active
			&& transaction->transaction_slot < REGISTRY_MAX_PUBLICATIONS
			&& registry->connect_incarnations[transaction->transaction_slot]
				== transaction->incarnation)
		registry->connect_incarnations[transaction->transaction_slot] = 0;
	transaction->active = false;
}

registry_status_t registry_watch_create(registry_t *registry,
		uint64_t client_identity, const registry_key_t *filter,
		bool interface_present, uint64_t event_endpoint, bool include_existing,
		uint64_t *out_watch_identity) {
	registry_watch_create_tx_t transaction;
	registry_status_t status = registry_watch_create_prepare(registry,
		client_identity, filter, interface_present, event_endpoint,
		include_existing, &transaction, out_watch_identity);
	if(status != REGISTRY_OK) return status;
	return registry_watch_create_commit(registry, &transaction);
}

registry_status_t registry_watch_create_prepare(registry_t *registry,
		uint64_t client_identity, const registry_key_t *filter,
		bool interface_present, uint64_t event_endpoint, bool include_existing,
		registry_watch_create_tx_t *transaction,
		uint64_t *out_watch_identity) {
	if(!registry || !filter || !event_endpoint || !transaction
			|| !out_watch_identity || !prefix_valid(filter, interface_present))
		return REGISTRY_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	if(!enrollment_find(registry, client_identity))
		return REGISTRY_NOT_AUTHORIZED;
	if(registry->next_watch_identity == 0
			|| registry->next_watch_identity == UINT64_MAX) {
		registry->failed = true;
		return REGISTRY_RESOURCE_EXHAUSTED;
	}
	for(size_t i = 0; i < REGISTRY_MAX_WATCHES; i++) {
		if(registry->watches[i].occupied) continue;
		*transaction = (registry_watch_create_tx_t) {
			.filter = *filter,
			.slot = (uint16_t)i,
			.client_identity = client_identity,
			.event_endpoint = event_endpoint,
			.identity = registry->next_watch_identity,
			.previous_next_watch_identity = registry->next_watch_identity,
			.interface_present = interface_present,
			.include_existing = include_existing,
			.active = true,
		};
		*out_watch_identity = transaction->identity;
		return REGISTRY_OK;
	}
	return REGISTRY_RESOURCE_EXHAUSTED;
}

registry_status_t registry_watch_create_commit(registry_t *registry,
		registry_watch_create_tx_t *transaction) {
	if(!registry || !transaction || !transaction->active
			|| transaction->slot >= REGISTRY_MAX_WATCHES)
		return REGISTRY_INVALID_ARGUMENT;
	if(!registry_enter(registry)) {
		transaction->active = false;
		return REGISTRY_INTERNAL_ERROR;
	}
	if(registry->watches[transaction->slot].occupied
			|| registry->next_watch_identity != transaction->identity) {
		transaction->active = false;
		return REGISTRY_STALE_GENERATION;
	}
	registry->next_watch_identity++;
	registry_watch_t *watch = &registry->watches[transaction->slot];
	*watch = (registry_watch_t) {
		.identity = transaction->identity,
		.client_identity = transaction->client_identity,
		.event_endpoint = transaction->event_endpoint,
		.filter = transaction->filter,
		.interface_present = transaction->interface_present,
		.occupied = true,
	};
	if(transaction->include_existing) {
		for(size_t p = 0; p < REGISTRY_MAX_PUBLICATIONS; p++) {
			registry_publication_t *publication = &registry->publications[p];
			if(publication->state == REGISTRY_PUBLICATION_LIVE
					&& watch_matches(watch, &publication->key)) {
				registry_event_t event = {
					.key = publication->key,
					.generation = publication->generation,
					.sequence = publication->sequence,
					.type = REGISTRY_EVENT_ADDED,
					.major = publication->major,
					.minor = publication->minor,
				};
				watch_enqueue(watch, &event);
			}
		}
	}
	transaction->active = false;
	return REGISTRY_OK;
}

void registry_watch_create_abort(registry_t *registry,
		registry_watch_create_tx_t *transaction) {
	(void)registry;
	if(transaction) transaction->active = false;
}

registry_status_t registry_watch_pop(registry_t *registry,
		uint64_t client_identity, uint64_t watch_identity,
		registry_event_t *out_event) {
	if(!registry || !out_event) return REGISTRY_INVALID_ARGUMENT;
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	registry_watch_t *watch = watch_find(registry, watch_identity);
	if(!watch) return REGISTRY_NOT_FOUND;
	if(watch->client_identity != client_identity)
		return REGISTRY_NOT_AUTHORIZED;
	if(watch->count == 0) return watch->overflow_pending
		? REGISTRY_OVERFLOW_REQUIRED : REGISTRY_NOT_FOUND;
	*out_event = watch->queue[watch->head];
	watch->head = (uint8_t)((watch->head + 1) % REGISTRY_WATCH_QUEUE_DEPTH);
	watch->count--;
	if(watch->overflow_pending && watch->count < REGISTRY_WATCH_QUEUE_DEPTH) {
		registry_event_t overflow = {
			.type = REGISTRY_EVENT_OVERFLOW,
			.sequence = watch->overflow_from_sequence,
		};
		uint8_t index = (uint8_t)((watch->head + watch->count)
			% REGISTRY_WATCH_QUEUE_DEPTH);
		watch->queue[index] = overflow;
		watch->count++;
		watch->overflow_pending = false;
	}
	return REGISTRY_OK;
}

static registry_cursor_t *cursor_find(registry_t *registry,
		uint64_t identity) {
	for(size_t i = 0; i < REGISTRY_MAX_CURSORS; i++)
		if(registry->cursors[i].occupied
				&& registry->cursors[i].identity == identity)
			return &registry->cursors[i];
	return NULL;
}

static void snapshot_record_copy(registry_snapshot_record_t *record,
		const registry_publication_t *publication, uint64_t epoch) {
	*record = (registry_snapshot_record_t) {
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

registry_status_t registry_rescan_prepare(registry_t *registry,
		uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
		uint64_t cursor, uint64_t expected_epoch,
		registry_rescan_tx_t *transaction,
		registry_rescan_page_t *out_page) {
	if(!registry || !transaction || !out_page) return REGISTRY_INVALID_ARGUMENT;
	bytes_zero(transaction, sizeof(*transaction));
	transaction->cursor_slot = UINT16_MAX;
	bytes_zero(out_page, sizeof(*out_page));
	if(!registry_enter(registry)) return REGISTRY_INTERNAL_ERROR;
	if(expected_epoch != registry->epoch) return REGISTRY_STALE_GENERATION;
	registry_watch_t *watch = watch_find(registry, watch_identity);
	if(!watch) return REGISTRY_NOT_FOUND;
	if(watch->client_identity != client_identity)
		return REGISTRY_NOT_AUTHORIZED;
	registry_cursor_t temporary = {0};
	registry_cursor_t *snapshot = &temporary;
	int cursor_slot = -1;
	if(cursor != 0) {
		snapshot = cursor_find(registry, cursor);
		if(!snapshot || snapshot->watch_identity != watch_identity
				|| now_ns > snapshot->expiry_ns) {
			if(snapshot) bytes_zero(snapshot, sizeof(*snapshot));
			return REGISTRY_STALE_GENERATION;
		}
		cursor_slot = (int)(snapshot - registry->cursors);
	} else {
		snapshot->watch_identity = watch_identity;
		snapshot->snapshot_sequence = registry->sequence;
		for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
			if(registry->publications[i].state == REGISTRY_PUBLICATION_LIVE
					&& watch_matches(watch, &registry->publications[i].key))
				snapshot_record_copy(&snapshot->records[snapshot->count++],
					&registry->publications[i], registry->epoch);
	}
	out_page->snapshot_sequence = snapshot->snapshot_sequence;
	out_page->epoch = registry->epoch;
	uint8_t end = snapshot->next + REGISTRY_RESCAN_PAGE;
	if(end < snapshot->next || end > snapshot->count) end = snapshot->count;
	for(uint8_t i = snapshot->next; i < end; i++)
		out_page->records[out_page->count++] = snapshot->records[i];
	if(end < snapshot->count) {
		if(cursor == 0) {
			registry_cursor_t *stored = NULL;
			for(size_t i = 0; i < REGISTRY_MAX_CURSORS; i++)
				if(!registry->cursors[i].occupied) { stored = &registry->cursors[i]; break; }
			if(!stored) return REGISTRY_RESOURCE_EXHAUSTED;
			if(registry->next_cursor_identity == 0
					|| registry->next_cursor_identity == UINT64_MAX
					|| registry->next_incarnation == 0
					|| registry->next_incarnation == UINT64_MAX)
				return REGISTRY_RESOURCE_EXHAUSTED;
			transaction->staged_cursor = *snapshot;
			transaction->staged_cursor.identity = registry->next_cursor_identity;
			transaction->staged_cursor.incarnation = registry->next_incarnation;
			transaction->staged_cursor.expiry_ns = now_ns > UINT64_MAX - 5000000000ULL
				? UINT64_MAX : now_ns + 5000000000ULL;
			transaction->staged_cursor.occupied = true;
			snapshot = &transaction->staged_cursor;
			cursor_slot = (int)(stored - registry->cursors);
			transaction->new_cursor = true;
			transaction->previous_next_cursor_identity =
				registry->next_cursor_identity;
			transaction->previous_next_incarnation = registry->next_incarnation;
		}
		out_page->next_cursor = snapshot->identity;
	}
	transaction->cursor_slot = cursor_slot < 0 ? UINT16_MAX : (uint16_t)cursor_slot;
	transaction->start = snapshot->next;
	transaction->end = end;
	transaction->cursor_incarnation = snapshot->incarnation;
	transaction->active = true;
	return REGISTRY_OK;
}

registry_status_t registry_rescan_commit(registry_t *registry,
		registry_rescan_tx_t *transaction) {
	if(!registry || !transaction || !transaction->active)
		return REGISTRY_INVALID_ARGUMENT;
	if(!registry_enter(registry)) {
		registry_rescan_abort(registry, transaction);
		return REGISTRY_INTERNAL_ERROR;
	}
	if(transaction->cursor_slot != UINT16_MAX) {
		if(transaction->cursor_slot >= REGISTRY_MAX_CURSORS)
			return REGISTRY_INVALID_ARGUMENT;
		registry_cursor_t *cursor =
			&registry->cursors[transaction->cursor_slot];
		if(transaction->new_cursor) {
			if(cursor->occupied
					|| registry->next_cursor_identity
						!= transaction->previous_next_cursor_identity
					|| registry->next_incarnation
						!= transaction->previous_next_incarnation) {
				transaction->active = false;
				return REGISTRY_STALE_GENERATION;
			}
			*cursor = transaction->staged_cursor;
			registry->next_cursor_identity++;
			registry->next_incarnation++;
		}
		if(!cursor->occupied || cursor->incarnation != transaction->cursor_incarnation
				|| cursor->next != transaction->start) {
			transaction->active = false;
			return REGISTRY_STALE_GENERATION;
		}
		cursor->next = transaction->end;
		if(cursor->next == cursor->count) bytes_zero(cursor, sizeof(*cursor));
	}
	transaction->active = false;
	return REGISTRY_OK;
}

void registry_rescan_abort(registry_t *registry,
		registry_rescan_tx_t *transaction) {
	(void)registry;
	if(!transaction) return;
	transaction->active = false;
}

registry_status_t registry_rescan(registry_t *registry,
		uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
		uint64_t cursor, uint64_t expected_epoch,
		registry_rescan_page_t *out_page) {
	registry_rescan_tx_t transaction;
	registry_status_t status = registry_rescan_prepare(registry, now_ns,
		client_identity, watch_identity, cursor, expected_epoch, &transaction,
		out_page);
	if(status != REGISTRY_OK) return status;
	return registry_rescan_commit(registry, &transaction);
}
