#pragma once

#include <service/experimental/registry.h>

zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_parse_publish_descriptor(
	const void *snapshot, size_t snapshot_size, registry_key_t *out_key,
	uint16_t *out_major, uint16_t *out_minor,
	registry_property_t *out_properties,
	uint8_t *out_property_count, uint64_t *out_provider_nonce,
	uint64_t *out_expected_generation, uint32_t *out_listener_queue_depth,
	uint32_t *out_maximum_inline_bytes,
	uint32_t *out_maximum_queued_inline_bytes);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_serialize_publish_descriptor(
	const registry_key_t *key, uint16_t major, uint16_t minor,
	const registry_property_t *properties, uint8_t property_count,
	uint32_t listener_queue_depth, uint32_t maximum_inline_bytes,
	uint32_t maximum_queued_inline_bytes, uint64_t provider_nonce,
	uint64_t expected_generation, void *out_descriptor, size_t out_capacity,
	size_t *out_size);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_parse_connect_descriptor(
	const void *snapshot, size_t snapshot_size, registry_key_t *out_key,
	uint16_t *out_major, uint16_t *out_minimum_minor,
	registry_property_t *out_properties,
	uint8_t *out_property_count, uint64_t *out_minimum_generation);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_serialize_connect_descriptor(
	const registry_key_t *key, uint16_t major, uint16_t minimum_minor,
	const registry_property_t *properties, uint8_t property_count,
	uint64_t requested_endpoint_rights, uint32_t requested_capability_flags,
	uint64_t minimum_generation, void *out_descriptor, size_t out_capacity,
	size_t *out_size);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_parse_watch_descriptor(
	const void *snapshot, size_t snapshot_size, registry_key_t *out_filter,
	bool *out_interface_present, bool *out_include_existing);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_serialize_watch_descriptor(
	const registry_key_t *filter, bool interface_present,
	bool include_existing, void *out_descriptor, size_t out_capacity,
	size_t *out_size);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_parse_rescan_descriptor(
	const void *snapshot, size_t snapshot_size, uint64_t *out_watch_identity,
	uint64_t *out_cursor, uint64_t *out_expected_epoch);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_serialize_rescan_descriptor(
	uint64_t watch_identity, uint64_t cursor, uint64_t expected_epoch,
	void *out_descriptor, size_t out_capacity, size_t *out_size);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_serialize_watch_event(
	const zero_experimental_registry_wire_v1_event_t *event,
	uint64_t request_id,
	uint8_t out_inline[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX],
	uint32_t *out_size);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_dispatch_prepare(registry_t *registry,
	uint64_t enrollment_identity, const void *inline_message,
	size_t inline_size, const void *descriptor_snapshot,
	size_t descriptor_size, const registry_dispatch_completion_t *completion,
	registry_dispatch_tx_t *transaction, registry_dispatch_output_t *out);
zero_experimental_registry_wire_v1_status_t
zero_experimental_registry_wire_v1_dispatch_commit(registry_t *registry,
	registry_dispatch_tx_t *transaction);
void zero_experimental_registry_wire_v1_dispatch_abort(registry_t *registry,
	registry_dispatch_tx_t *transaction);
