#include <string.h>

#include <service/experimental/registry.h>
#include <service/experimental/registry_worker.h>
#include <service/experimental/supervisor.h>
#include <service/experimental/registry_wire_codec.h>
#include <zero/abi.h>

#include "test.h"

static registry_key_t test_key(unsigned index) {
	registry_key_t key = {0};
	key.name_length = (uint8_t)snprintf(key.name, sizeof(key.name),
		"svc/test%u", index);
	key.interface_id[0] = 0x5a;
	key.interface_id[15] = (uint8_t)(index + 1);
	return key;
}

typedef union test_descriptor_buffer {
	max_align_t alignment;
	uint8_t bytes[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_MAX];
} test_descriptor_buffer_t;

static void init_message(zero_experimental_registry_wire_v1_message_header_t *message,
		uint16_t opcode, uint64_t descriptor_handle, uint32_t size) {
	memset(message, 0, size);
	message->magic = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC;
	message->version = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION;
	message->opcode = opcode;
	message->size = size;
	message->request_id = 0x123456789abcdef0ULL;
	message->descriptor_handle = descriptor_handle;
}

static size_t init_publish_descriptor(test_descriptor_buffer_t *buffer,
		bool with_properties) {
	memset(buffer, 0, sizeof(*buffer));
	zero_experimental_registry_wire_v1_publish_descriptor_t *descriptor = (void *)buffer->bytes;
	descriptor->header.size = sizeof(*descriptor)
		+ (with_properties ? 2 * sizeof(zero_experimental_registry_wire_v1_property_record_t) : 0);
	descriptor->header.version = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION;
	descriptor->name_length = 8;
	memcpy(descriptor->name, "svc/wire", 8);
	descriptor->interface_id[0] = 0x5a;
	descriptor->major = 1;
	descriptor->minor = 3;
	descriptor->listener_queue_depth = 4;
	descriptor->maximum_inline_bytes = 64;
	descriptor->maximum_queued_inline_bytes = 256;
	descriptor->provider_nonce = 0xabc;
	if(with_properties) {
		descriptor->property_count = 2;
		descriptor->properties_offset = sizeof(*descriptor);
		zero_experimental_registry_wire_v1_property_record_t *properties =
			(void *)(buffer->bytes + sizeof(*descriptor));
		properties[0].key_length = 4;
		properties[0].value_length = 3;
		memcpy(properties[0].key, "arch", 4);
		memcpy(properties[0].value, "x64", 3);
		properties[1].key_length = 4;
		properties[1].value_length = 4;
		memcpy(properties[1].key, "mode", 4);
		memcpy(properties[1].value, "fast", 4);
	}
	return descriptor->header.size;
}

static size_t init_connect_descriptor(test_descriptor_buffer_t *buffer,
		const char *mode_value) {
	memset(buffer, 0, sizeof(*buffer));
	zero_experimental_registry_wire_v1_connect_descriptor_t *descriptor = (void *)buffer->bytes;
	descriptor->header.size = sizeof(*descriptor)
		+ sizeof(zero_experimental_registry_wire_v1_property_record_t);
	descriptor->header.version = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION;
	descriptor->name_length = 8;
	descriptor->property_count = 1;
	descriptor->major = 1;
	descriptor->minimum_minor = 2;
	descriptor->interface_id[0] = 0x5a;
	memcpy(descriptor->name, "svc/wire", 8);
	descriptor->requested_endpoint_rights = 1;
	descriptor->minimum_generation = 1;
	descriptor->properties_offset = sizeof(*descriptor);
	zero_experimental_registry_wire_v1_property_record_t *property =
		(void *)(buffer->bytes + sizeof(*descriptor));
	property->key_length = 4;
	property->value_length = 4;
	memcpy(property->key, "mode", 4);
	memcpy(property->value, mode_value, 4);
	return descriptor->header.size;
}

static bool registry_wire_malformed_test(void) {
	registry_t registry;
	registry_init(&registry, 33);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	zero_experimental_registry_wire_v1_message_header_t message;
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH, 99, sizeof(message));
	test_descriptor_buffer_t descriptor;
	size_t descriptor_size = init_publish_descriptor(&descriptor, true);
	registry_dispatch_completion_t completion = {
		.publication_listener_source_handle = 100,
		.publication_lease_source_handle = 101,
	};
	registry_dispatch_output_t output;
	registry_dispatch_tx_t dispatch;
	zero_experimental_registry_wire_v1_status_t status;

	zero_experimental_registry_wire_v1_message_header_t bad = message;
	bad.magic = 0;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &bad, sizeof(bad),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT && output.inline_size == 40);
	bad = message;
	bad.version = 2;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &bad, sizeof(bad),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	bad = message;
	bad.size--;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &bad, sizeof(bad),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	bad = message;
	bad.flags = 1;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &bad, sizeof(bad),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	bad = message;
	bad.descriptor_handle = 0;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &bad, sizeof(bad),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);

	uint8_t saved = descriptor.bytes[4];
	descriptor.bytes[4] = 2;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	descriptor.bytes[4] = saved;
	descriptor.bytes[8] = 1;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	descriptor.bytes[8] = 0;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes + 1, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);

	zero_experimental_registry_wire_v1_publish_descriptor_t *publish = (void *)descriptor.bytes;
	uint32_t offset = publish->properties_offset;
	publish->properties_offset++;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	publish->properties_offset = offset;
	zero_experimental_registry_wire_v1_property_record_t *properties =
		(void *)(descriptor.bytes + offset);
	properties[0].flags = 1;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	properties[0].flags = 0;
	properties[0].key[4] = 1;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	properties[0].key[4] = 0;
	memcpy(properties[1].key, "arch", 4);
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	descriptor_size = init_publish_descriptor(&descriptor, true);
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, 191, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	publish = (void *)descriptor.bytes;
	publish->header.size = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_MAX + 1;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	descriptor_size = init_publish_descriptor(&descriptor, true);
	publish = (void *)descriptor.bytes;
	publish->name[0] = '/';
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	descriptor_size = init_publish_descriptor(&descriptor, true);
	publish = (void *)descriptor.bytes;
	memset(publish->interface_id, 0, sizeof(publish->interface_id));
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	descriptor_size = init_publish_descriptor(&descriptor, true);
	publish = (void *)descriptor.bytes;
	publish->major = 0;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	descriptor_size = init_publish_descriptor(&descriptor, true);
	publish = (void *)descriptor.bytes;
	publish->properties_offset = (uint32_t)descriptor_size;
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message, sizeof(message),
		descriptor.bytes, descriptor_size, &completion, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_INVALID_ARGUMENT);
	return true;
}

static bool registry_wire_dispatch_test(void) {
	registry_t registry;
	registry_init(&registry, 44);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 2, false)
		== REGISTRY_OK);
	zero_experimental_registry_wire_v1_message_header_t message;
	test_descriptor_buffer_t descriptor;
	registry_dispatch_output_t output;
	registry_dispatch_completion_t completion = {
		.publication_listener_source_handle = 100,
		.publication_lease_source_handle = 101,
	};
	registry_dispatch_tx_t dispatch;
	zero_experimental_registry_wire_v1_status_t status;
	registry_key_t serialized_key = {
		.name_length = 8,
		.name = "svc/wire",
	};
	serialized_key.interface_id[0] = 0x5a;
	registry_property_t serialized_properties[2] = {
		{ .key_length = 4, .value_length = 3,
			.key = "arch", .value = "x64" },
		{ .key_length = 4, .value_length = 4,
			.key = "mode", .value = "fast" },
	};
	size_t serialized_size;
	TEST_CHECK(zero_experimental_registry_wire_v1_serialize_publish_descriptor(&serialized_key, 1, 3,
		serialized_properties, 2, 4, 64, 256, 0xabc, 0, descriptor.bytes,
		sizeof(descriptor.bytes), &serialized_size) == REGISTRY_OK);
	registry_key_t parsed_key;
	registry_property_t parsed_properties[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX];
	uint8_t parsed_count;
	uint16_t parsed_major, parsed_minor;
	uint64_t parsed_nonce, parsed_generation;
	uint32_t parsed_queue_depth, parsed_maximum_inline,
		parsed_maximum_queued_inline;
	TEST_CHECK(zero_experimental_registry_wire_v1_parse_publish_descriptor(descriptor.bytes,
		serialized_size, &parsed_key, &parsed_major, &parsed_minor,
		parsed_properties, &parsed_count, &parsed_nonce, &parsed_generation,
		&parsed_queue_depth, &parsed_maximum_inline,
		&parsed_maximum_queued_inline)
		== REGISTRY_OK && parsed_count == 2 && parsed_major == 1
		&& parsed_minor == 3 && parsed_nonce == 0xabc
		&& parsed_queue_depth == 4 && parsed_maximum_inline == 64
		&& parsed_maximum_queued_inline == 256);
	size_t descriptor_size = init_publish_descriptor(&descriptor, true);
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH, 90, sizeof(message));
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message,
		sizeof(message), descriptor.bytes, descriptor_size, &completion,
		&dispatch, &output);
	TEST_CHECK(status == REGISTRY_OK
		&& zero_experimental_registry_wire_v1_dispatch_commit(&registry, &dispatch) == REGISTRY_OK
		&& output.inline_size == 72
		&& output.inline_bytes[6] == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH_REPLY
		&& output.close_descriptor);
	TEST_CHECK(registry.publications[0].property_count == 2
		&& memcmp(registry.publications[0].properties[1].value,
			"fast", 4) == 0);

	descriptor_size = init_connect_descriptor(&descriptor, "fast");
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT, 91, sizeof(message));
	completion = (registry_dispatch_completion_t) {
		.client_endpoint_reply_handle = 200,
	};
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), descriptor.bytes, descriptor_size, &completion,
		&dispatch, &output);
	TEST_CHECK(status == REGISTRY_OK
		&& zero_experimental_registry_wire_v1_dispatch_commit(&registry, &dispatch) == REGISTRY_OK
		&& output.inline_size == 72
		&& output.inline_bytes[6] == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT_REPLY);
	descriptor_size = init_connect_descriptor(&descriptor, "slow");
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), descriptor.bytes, descriptor_size, &completion,
		&dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_NOT_FOUND);

	init_message(&message, 99, 0, sizeof(message));
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), NULL, 0, NULL, &dispatch, &output);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(status == REGISTRY_NOT_SUPPORTED
		&& output.status == REGISTRY_NOT_SUPPORTED);
	return true;
}

static bool registry_wire_watch_rescan_test(void) {
	registry_t registry;
	registry_init(&registry, 55);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 2, false)
		== REGISTRY_OK);
	test_descriptor_buffer_t buffer;
	memset(&buffer, 0, sizeof(buffer));
	zero_experimental_registry_wire_v1_watch_descriptor_t *watch_descriptor = (void *)buffer.bytes;
	watch_descriptor->header.size = sizeof(*watch_descriptor);
	watch_descriptor->header.version = 1;
	watch_descriptor->prefix_length = 4;
	memcpy(watch_descriptor->prefix, "svc/", 4);
	watch_descriptor->watch_flags = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_INCLUDE_EXISTING;
	registry_key_t serialized_filter = { .name_length = 4, .name = "svc/" };
	size_t serialized_size;
	TEST_CHECK(zero_experimental_registry_wire_v1_serialize_watch_descriptor(&serialized_filter, false,
		true, buffer.bytes, sizeof(buffer.bytes), &serialized_size)
		== REGISTRY_OK && serialized_size == 160);
	zero_experimental_registry_wire_v1_message_header_t message;
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE, 92, sizeof(message));
	registry_dispatch_completion_t completion = {
		.watch_send_handle = 300,
	};
	registry_dispatch_output_t output;
	registry_dispatch_tx_t dispatch;
	zero_experimental_registry_wire_v1_status_t status =
		zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2,
		&message, sizeof(message), buffer.bytes, sizeof(*watch_descriptor),
		&completion, &dispatch, &output);
	TEST_CHECK(status == REGISTRY_OK
		&& zero_experimental_registry_wire_v1_dispatch_commit(&registry, &dispatch) == REGISTRY_OK
		&& output.inline_size == 72);
	uint64_t watch_identity;
	memcpy(&watch_identity, output.inline_bytes + 40, sizeof(watch_identity));
	registry_key_t publication_key = test_key(7);
	registry_publish_tx_t publication;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &publication_key, 1, 0,
		77, 0, &publication) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &publication, 400, 401,
		NULL) == REGISTRY_OK);

	registry_key_t event_key = test_key(1);
	zero_experimental_registry_wire_v1_event_t event = {
		.name_length = event_key.name_length,
		.generation = 3,
		.sequence = 8,
		.type = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_REMOVED,
		.remove_reason = 2,
		.major = 1,
		.minor = 4,
	};
	memcpy(event.interface_id, event_key.interface_id, 16);
	memcpy(event.name, event_key.name, event_key.name_length);
	uint8_t wire[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX];
	uint32_t wire_size;
	TEST_CHECK(zero_experimental_registry_wire_v1_serialize_watch_event(&event, 7, wire, &wire_size)
		== REGISTRY_OK && wire_size == 176
		&& wire[6] == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_EVENT && wire[32] == 2
		&& wire[34] == 2 && wire[36] == event.name_length);
	event = (zero_experimental_registry_wire_v1_event_t) {
		.type = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_OVERFLOW,
		.sequence = 99,
	};
	TEST_CHECK(zero_experimental_registry_wire_v1_serialize_watch_event(&event, 8, wire, &wire_size)
		== REGISTRY_OK && wire[36] == 0 && wire[160] == 0
		&& wire[168] == 99);

	memset(&buffer, 0, sizeof(buffer));
	zero_experimental_registry_wire_v1_rescan_descriptor_t *rescan = (void *)buffer.bytes;
	rescan->header.size = sizeof(*rescan);
	rescan->header.version = 1;
	rescan->watch_identity = watch_identity;
	rescan->expected_registry_epoch = 55;
	TEST_CHECK(zero_experimental_registry_wire_v1_serialize_rescan_descriptor(watch_identity, 0, 55,
		buffer.bytes, sizeof(buffer.bytes), &serialized_size)
		== REGISTRY_OK && serialized_size == 48);
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN, 93, sizeof(message));
	completion = (registry_dispatch_completion_t) {
		.now_ns = 100,
		.result_slice_reply_handle = 500,
		.result_slice_delivered = true,
	};
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), buffer.bytes, sizeof(*rescan), &completion, &dispatch,
		&output);
	TEST_CHECK(status == REGISTRY_OK
		&& zero_experimental_registry_wire_v1_dispatch_commit(&registry, &dispatch) == REGISTRY_OK
		&& output.inline_size == 88
		&& output.inline_bytes[6] == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN_REPLY
		&& output.inline_bytes[56] == (uint8_t)500
		&& output.inline_bytes[64] == 1
		&& output.inline_bytes[68] == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE);
	return true;
}

static bool registry_transaction_test(void) {
	registry_t registry;
	registry_init(&registry, 77);
	TEST_CHECK(registry_enroll(&registry, 10, 100, 101, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 20, 200, 201, 2, false)
		== REGISTRY_OK);
	registry_key_t key = test_key(0);
	registry_publish_tx_t publish;
	TEST_CHECK(registry_publish_prepare(&registry, 10, &key, 1, 2,
		0xabc, 0, &publish) == REGISTRY_OK);
	registry_publish_abort(&registry, &publish);
	TEST_CHECK(registry.generation_floor[0] == 0);
	TEST_CHECK(registry_publish_prepare(&registry, 10, &key, 1, 2,
		0xabc, 0, &publish) == REGISTRY_OK);
	uint64_t generation;
	TEST_CHECK(registry_publish_commit(&registry, &publish, 300, 301,
		&generation) == REGISTRY_OK && generation == 1);
	registry_connect_tx_t connect;
	TEST_CHECK(registry_connect_prepare(&registry, 20, &key, 1, 1, 1,
		&connect) == REGISTRY_OK && connect.listener == 300);
	uint64_t handle;
	TEST_CHECK(registry_connect_commit(&registry, &connect, 400, &handle,
		&generation) == REGISTRY_OK && handle == 400 && generation == 1);
	TEST_CHECK(registry_unpublish(&registry, 10, &key, 1, 1)
		== REGISTRY_OK);
	TEST_CHECK(registry_connect_prepare(&registry, 20, &key, 1, 1, 0,
		&connect) == REGISTRY_NOT_FOUND);
	TEST_CHECK(registry_publish_prepare(&registry, 10, &key, 1, 3,
		0xdef, 0, &publish) == REGISTRY_STALE_GENERATION);
	TEST_CHECK(registry_publish_prepare(&registry, 10, &key, 1, 3,
		0xdef, 1, &publish) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &publish, 302, 303,
		&generation) == REGISTRY_OK && generation == 2);
	TEST_CHECK(registry_connect_prepare(&registry, 20, &key, 1, 1, 0,
		&connect) == REGISTRY_OK && connect.listener == 302);
	registry_provider_dead(&registry, 10, 2);
	TEST_CHECK(registry_connect_commit(&registry, &connect, 401, NULL, NULL)
		== REGISTRY_PROVIDER_DEAD);
	return true;
}

static bool registry_watch_test(void) {
	registry_t registry;
	registry_init(&registry, 9);
	TEST_CHECK(registry_enroll(&registry, 1, 11, 12, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 21, 22, 1, false)
		== REGISTRY_OK);
	registry_key_t filter = { .name_length = 4 };
	memcpy(filter.name, "svc/", 4);
	uint64_t watch;
	TEST_CHECK(registry_watch_create(&registry, 2, &filter, false, 50,
		false, &watch) == REGISTRY_OK);
	for(unsigned i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_key_t key = test_key(i);
		registry_publish_tx_t tx;
		TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0,
			i + 1, 0, &tx) == REGISTRY_OK);
		TEST_CHECK(registry_publish_commit(&registry, &tx, 1000 + i,
			2000 + i, NULL) == REGISTRY_OK);
	}
	registry_key_t first = test_key(0);
	TEST_CHECK(registry_unpublish(&registry, 1, &first, 1, 7)
		== REGISTRY_OK);
	registry_event_t event;
	for(unsigned i = 0; i < REGISTRY_WATCH_QUEUE_DEPTH; i++)
		TEST_CHECK(registry_watch_pop(&registry, 2, watch, &event)
			== REGISTRY_OK && event.type == REGISTRY_EVENT_ADDED);
	TEST_CHECK(registry_watch_pop(&registry, 2, watch, &event)
		== REGISTRY_OK && event.type == REGISTRY_EVENT_OVERFLOW
		&& event.sequence != 0);
	registry_rescan_page_t page;
	TEST_CHECK(registry_rescan(&registry, 100, 2, watch, 0, 8, &page)
		== REGISTRY_STALE_GENERATION);
	TEST_CHECK(registry_rescan(&registry, 100, 2, watch, 0, 9, &page)
		== REGISTRY_OK && page.count == REGISTRY_RESCAN_PAGE
		&& page.next_cursor != 0);
	uint64_t cursor = page.next_cursor;
	TEST_CHECK(registry_rescan(&registry, 101, 2, watch, cursor, 9, &page)
		== REGISTRY_OK
		&& page.count == REGISTRY_MAX_PUBLICATIONS
			- REGISTRY_RESCAN_PAGE - 1
		&& page.next_cursor == 0);
	TEST_CHECK(registry_rescan(&registry, 102, 2, watch, cursor, 9, &page)
		== REGISTRY_STALE_GENERATION);
	return true;
}

static bool supervisor_test(void) {
	supervisor_t supervisor;
	supervisor_init(&supervisor, 3, 10, 25);
	uint64_t restart;
	TEST_CHECK(supervisor_record_failure(&supervisor, 100, &restart)
		&& restart == 110);
	TEST_CHECK(supervisor_record_failure(&supervisor, 100, &restart)
		&& restart == 120);
	TEST_CHECK(supervisor_record_failure(&supervisor, 100, &restart)
		&& restart == 125);
	supervisor_init(&supervisor, 4, 3, 5);
	TEST_CHECK(supervisor_record_failure(&supervisor, 0, &restart)
		&& restart == 3);
	TEST_CHECK(supervisor_record_failure(&supervisor, 0, &restart)
		&& restart == 5);
	TEST_CHECK(supervisor_record_failure(&supervisor, UINT64_MAX - 1,
		&restart) && restart == UINT64_MAX);
	supervisor_init(&supervisor, 3, UINT64_MAX - 1, UINT64_MAX);
	TEST_CHECK(supervisor_record_failure(&supervisor, 0, &restart)
		&& restart == UINT64_MAX - 1);
	TEST_CHECK(supervisor_record_failure(&supervisor, 0, &restart)
		&& restart == UINT64_MAX);
	TEST_CHECK(supervisor_record_failure(&supervisor, 0, &restart)
		&& restart == UINT64_MAX);
	TEST_CHECK(!supervisor_record_failure(&supervisor, 100, &restart)
		&& supervisor.exhausted);
	supervisor_record_stable(&supervisor);
	TEST_CHECK(supervisor.attempts == 0 && !supervisor.exhausted);
	return true;
}

static bool registry_aba_test(void) {
	registry_t registry;
	registry_init(&registry, 100);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	registry_key_t key = test_key(0);
	registry_publish_tx_t first;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 1, 1, 0,
		&first) == REGISTRY_OK);
	registry_publish_tx_t stale_publish = first;
	registry_publish_abort(&registry, &first);
	TEST_CHECK(!registry.generation_key_used[0]);
	registry_publish_tx_t second;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 2, 2, 0,
		&second) == REGISTRY_OK && second.slot == stale_publish.slot
		&& second.incarnation != stale_publish.incarnation);
	TEST_CHECK(registry_publish_commit(&registry, &stale_publish, 30, 31,
		NULL) == REGISTRY_STALE_GENERATION);
	registry_publish_abort(&registry, &stale_publish);
	TEST_CHECK(registry_publish_commit(&registry, &second, 32, 33, NULL)
		== REGISTRY_OK && registry.publications[second.slot].minor == 2);

	registry_connect_tx_t connect;
	TEST_CHECK(registry_connect_prepare(&registry, 2, &key, 1, 0, 1,
		&connect) == REGISTRY_OK);
	registry_connect_tx_t stale_connect = connect;
	registry_connect_abort(&registry, &connect);
	registry_connect_tx_t replacement;
	TEST_CHECK(registry_connect_prepare(&registry, 2, &key, 1, 0, 1,
		&replacement) == REGISTRY_OK
		&& replacement.transaction_slot == stale_connect.transaction_slot
		&& replacement.incarnation != stale_connect.incarnation);
	TEST_CHECK(registry_connect_commit(&registry, &stale_connect, 40, NULL,
		NULL) == REGISTRY_STALE_GENERATION);
	TEST_CHECK(registry_connect_commit(&registry, &replacement, 41, NULL,
		NULL) == REGISTRY_OK);
	return true;
}

static bool registry_generation_poisoning_test(void) {
	registry_t registry;
	registry_init(&registry, 101);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	for(unsigned i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_key_t key = test_key(i);
		registry_publish_tx_t transaction;
		TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0, i + 1,
			1, &transaction) == REGISTRY_STALE_GENERATION);
	}
	for(unsigned i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		TEST_CHECK(!registry.generation_key_used[i]);
	registry_key_t key = test_key(99);
	registry_publish_tx_t transaction;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0, 100, 0,
		&transaction) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &transaction, 0, 51, NULL)
		== REGISTRY_INVALID_ARGUMENT && !transaction.active
		&& !registry.generation_key_used[0]);
	registry.sequence = UINT64_MAX;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0, 101, 0,
		&transaction) == REGISTRY_RESOURCE_EXHAUSTED && !transaction.active
		&& registry.publications[0].state == REGISTRY_PUBLICATION_FREE
		&& registry.generation_floor[0] == 0 && registry.failed);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_INTERNAL_ERROR);
	return true;
}

static bool registry_rescan_transaction_test(void) {
	registry_t registry;
	registry_init(&registry, 102);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 3, 30, 31, 1, false)
		== REGISTRY_OK);
	registry_property_t property = {
		.key_length = 4,
		.value_length = 3,
		.key = "mode",
		.value = "old",
	};
	for(unsigned i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_key_t key = test_key(i);
		registry_publish_tx_t transaction;
		TEST_CHECK(registry_publish_prepare_properties(&registry, 1, &key, 1,
			(uint16_t)i, &property, 1, i + 1, 0, &transaction)
			== REGISTRY_OK);
		TEST_CHECK(registry_publish_commit(&registry, &transaction, 100 + i,
			200 + i, NULL) == REGISTRY_OK);
	}
	registry_key_t filter = { .name_length = 4, .name = "svc/" };
	uint64_t watch;
	TEST_CHECK(registry_watch_create(&registry, 2, &filter, false, 60, false,
		&watch) == REGISTRY_OK);
	registry_rescan_page_t first;
	registry_rescan_tx_t first_tx;
	TEST_CHECK(registry_rescan_prepare(&registry, UINT64_MAX - 1, 2, watch, 0,
		102, &first_tx, &first) == REGISTRY_OK
		&& first.count == REGISTRY_RESCAN_PAGE
		&& first.next_cursor != 0
		&& first_tx.staged_cursor.expiry_ns == UINT64_MAX
		&& !registry.cursors[first_tx.cursor_slot].occupied);
	TEST_CHECK(registry_rescan_commit(&registry, &first_tx) == REGISTRY_OK);
	uint64_t cursor = first.next_cursor;
	registry_rescan_page_t retry1, retry2;
	registry_rescan_tx_t retry_tx;
	TEST_CHECK(registry_rescan_prepare(&registry, UINT64_MAX - 1, 2, watch,
		cursor, 102, &retry_tx, &retry1) == REGISTRY_OK);
	registry_rescan_abort(&registry, &retry_tx);
	TEST_CHECK(registry_rescan_prepare(&registry, UINT64_MAX - 1, 2, watch,
		cursor, 102, &retry_tx, &retry2) == REGISTRY_OK
		&& retry1.count == retry2.count
		&& memcmp(retry1.records, retry2.records,
			retry1.count * sizeof(retry1.records[0])) == 0);

	for(unsigned i = REGISTRY_RESCAN_PAGE;
			i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_key_t key = test_key(i);
		TEST_CHECK(registry_unpublish(&registry, 1, &key, 1, 1)
			== REGISTRY_OK);
		registry_publish_tx_t replacement;
		TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 99,
			1000 + i, 1, &replacement) == REGISTRY_OK);
		TEST_CHECK(registry_publish_commit(&registry, &replacement, 300 + i,
			400 + i, NULL) == REGISTRY_OK);
	}
	TEST_CHECK(retry2.records[0].minor == REGISTRY_RESCAN_PAGE
		&& retry2.records[0].property_count == 1
		&& memcmp(retry2.records[0].properties[0].value, "old", 3) == 0);
	TEST_CHECK(registry_rescan_prepare(&registry, UINT64_MAX - 1, 3, watch,
		cursor, 102, &first_tx, &first) == REGISTRY_NOT_AUTHORIZED);
	TEST_CHECK(registry_watch_pop(&registry, 3, watch,
		&(registry_event_t){0}) == REGISTRY_NOT_AUTHORIZED);
	TEST_CHECK(registry_rescan_commit(&registry, &retry_tx) == REGISTRY_OK);
	return true;
}

typedef struct connect_recheck_context {
	registry_t *registry;
	unsigned calls;
} connect_recheck_context_t;

static void invalidate_connect_on_final_recheck(void *opaque) {
	connect_recheck_context_t *context = opaque;
	context->calls++;
	if(context->calls == 3)
		memset(&context->registry->publications[0], 0,
			sizeof(context->registry->publications[0]));
}

static bool registry_dispatch_rollback_test(void) {
	registry_t registry;
	registry_init(&registry, 103);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	registry_key_t key = {
		.name_length = 8,
		.name = "svc/wire",
	};
	key.interface_id[0] = 0x5a;
	registry_publish_tx_t publish;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 3, 1, 0,
		&publish) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &publish, 70, 71, NULL)
		== REGISTRY_OK);
	test_descriptor_buffer_t descriptor;
	size_t descriptor_size = init_connect_descriptor(&descriptor, "fast");
	zero_experimental_registry_wire_v1_connect_descriptor_t *connect_descriptor =
		(void *)descriptor.bytes;
	connect_descriptor->property_count = 0;
	connect_descriptor->properties_offset = 0;
	connect_descriptor->header.size = sizeof(*connect_descriptor);
	connect_descriptor->requested_endpoint_rights = 0x55;
	connect_descriptor->requested_capability_flags = 0xa5;
	zero_experimental_registry_wire_v1_message_header_t message;
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT, 90, sizeof(message));
	registry_dispatch_completion_t completion = {
		.client_endpoint_reply_handle = 0x1234,
	};
	registry_dispatch_output_t output;
	registry_dispatch_tx_t dispatch;
	connect_recheck_context_t context = { .registry = &registry };
	registry_set_owner_assert(&registry, invalidate_connect_on_final_recheck,
		&context);
	TEST_CHECK(zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), descriptor.bytes, sizeof(*connect_descriptor),
		&completion, &dispatch, &output) == REGISTRY_OK);
	zero_experimental_registry_wire_v1_status_t status =
		zero_experimental_registry_wire_v1_dispatch_commit(&registry,
		&dispatch);
	TEST_CHECK(status == REGISTRY_PROVIDER_DEAD);
	TEST_CHECK(output.rollback_required && output.rollback_handle == 0x1234
		&& output.actual_major == 1 && output.actual_minor == 3
		&& output.actual_endpoint_rights == 0x55
		&& output.actual_capability_flags == 0xa5);
	(void)descriptor_size;
	return true;
}

static bool registry_canonical_identity_test(void) {
	registry_t registry;
	registry_init(&registry, 104);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	registry_property_t property = {
		.key_length = 4,
		.value_length = 1,
		.key = "Mode",
		.value = "x",
	};
	registry_publish_tx_t transaction;
	registry_key_t key = test_key(0);
	TEST_CHECK(registry_publish_prepare_properties(&registry, 1, &key, 1, 0,
		&property, 1, 1, 0, &transaction) == REGISTRY_INVALID_ARGUMENT);
	property = (registry_property_t) {
		.key_length = 5, .value_length = 1, .key = ".mode", .value = "x" };
	TEST_CHECK(registry_publish_prepare_properties(&registry, 1, &key, 1, 0,
		&property, 1, 1, 0, &transaction) == REGISTRY_INVALID_ARGUMENT);
	registry_key_t prefix = { .name_length = 5, .name = "svc//" };
	uint64_t watch;
	TEST_CHECK(registry_watch_create(&registry, 1, &prefix, false, 80, false,
		&watch) == REGISTRY_INVALID_ARGUMENT);
	registry.next_watch_identity = UINT64_MAX;
	prefix = (registry_key_t) { .name_length = 4, .name = "svc/" };
	TEST_CHECK(registry_watch_create(&registry, 1, &prefix, false, 80, false,
		&watch) == REGISTRY_RESOURCE_EXHAUSTED && registry.failed
		&& registry.next_watch_identity == UINT64_MAX);
	return true;
}

typedef struct worker_fake {
	int send_results[4];
	uint32_t send_calls;
	uint16_t sent_types[4];
	uint64_t sent_sequences[4];
	int create_result;
	int seal_result;
	uint64_t next_handle;
	uint64_t closed[8];
	uint64_t close_targets[8];
	uint32_t close_count;
	int close_result;
	uint64_t next_branch;
	uint64_t prepared_branches[8];
	uint64_t branch_sources[8];
	uint64_t branch_targets[8];
	uint32_t branch_prepare_count;
	uint32_t branch_commit_count;
	uint32_t branch_rollback_count;
	int branch_prepare_result;
	bool branch_prepare_returns_ownership;
	int branch_commit_result;
	int branch_rollback_result;
	uint8_t created_bytes[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX];
	uint32_t created_size;
} worker_fake_t;

static uint16_t test_read_u16(const uint8_t *bytes) {
	return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

static uint32_t test_read_u32(const uint8_t *bytes) {
	return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8
		| (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static uint64_t test_read_u64(const uint8_t *bytes) {
	return (uint64_t)test_read_u32(bytes)
		| (uint64_t)test_read_u32(bytes + 4) << 32;
}

static int worker_fake_send(void *opaque, uint64_t endpoint,
		const void *inline_bytes, uint32_t inline_size) {
	worker_fake_t *fake = opaque;
	if(endpoint == 0 || inline_size != 176) return REGISTRY_WORKER_FAILED;
	uint32_t index = fake->send_calls++;
	if(index < TEST_ARRAY_SIZE(fake->sent_types)) {
		const uint8_t *bytes = inline_bytes;
		fake->sent_types[index] = test_read_u16(bytes + 32);
		fake->sent_sequences[index] = test_read_u64(bytes + 168);
	}
	return index < TEST_ARRAY_SIZE(fake->send_results)
		? fake->send_results[index] : REGISTRY_WORKER_OK;
}

static int worker_fake_close(void *opaque, uint64_t target, uint64_t handle) {
	worker_fake_t *fake = opaque;
	if(fake->close_count < TEST_ARRAY_SIZE(fake->closed)) {
		fake->closed[fake->close_count++] = handle;
		fake->close_targets[fake->close_count - 1] = target;
	}
	return fake->close_result;
}

static int worker_fake_branch_prepare(void *opaque, uint64_t source,
		uint64_t target, uint64_t rights, uint32_t flags, uint64_t *out_branch,
		uint64_t *out_handle) {
	worker_fake_t *fake = opaque;
	(void)flags;
	if(!source || !target || !rights) return -1;
	if(fake->branch_prepare_result != 0) {
		if(fake->branch_prepare_returns_ownership)
			*out_branch = ++fake->next_branch;
		return fake->branch_prepare_result;
	}
	uint32_t index = fake->branch_prepare_count++;
	*out_branch = ++fake->next_branch;
	*out_handle = ++fake->next_handle;
	if(index < TEST_ARRAY_SIZE(fake->prepared_branches)) {
		fake->prepared_branches[index] = *out_branch;
		fake->branch_sources[index] = source;
		fake->branch_targets[index] = target;
	}
	return 0;
}

static int worker_fake_branch_commit(void *opaque, uint64_t branch) {
	worker_fake_t *fake = opaque;
	if(!branch) return -1;
	fake->branch_commit_count++;
	return fake->branch_commit_result;
}

static int worker_fake_branch_rollback(void *opaque, uint64_t branch) {
	worker_fake_t *fake = opaque;
	if(branch) fake->branch_rollback_count++;
	return fake->branch_rollback_result;
}

static int worker_fake_create(void *opaque, const void *bytes, size_t size,
		uint64_t *out) {
	worker_fake_t *fake = opaque;
	if(fake->create_result != 0) return fake->create_result;
	if(size > sizeof(fake->created_bytes)) return -1;
	memcpy(fake->created_bytes, bytes, size);
	fake->created_size = (uint32_t)size;
	*out = ++fake->next_handle;
	return 0;
}

static int worker_fake_seal(void *opaque, uint64_t handle) {
	worker_fake_t *fake = opaque;
	return handle ? fake->seal_result : -1;
}

static int worker_fake_install_prepare(void *opaque, uint64_t source,
		uint64_t target, uint64_t *out_branch, uint64_t *out) {
	return worker_fake_branch_prepare(opaque, source, target, 1, 0, out_branch,
		out);
}

static const registry_worker_backend_t worker_fake_backend = {
	.endpoint_send = worker_fake_send,
	.capability_close = worker_fake_close,
	.capability_branch_prepare = worker_fake_branch_prepare,
	.capability_branch_commit = worker_fake_branch_commit,
	.capability_branch_rollback = worker_fake_branch_rollback,
	.result_slice_create = worker_fake_create,
	.result_slice_seal = worker_fake_seal,
	.result_slice_install_prepare = worker_fake_install_prepare,
};

static registry_status_t worker_fake_rescan(registry_t *registry,
		uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
		uint64_t cursor, uint64_t expected_epoch, worker_fake_t *fake,
		uint8_t wire_buffer[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX],
		registry_worker_rescan_result_t *out_result) {
	registry_worker_rescan_tx_t transaction;
	registry_status_t status = registry_worker_rescan_prepare(registry, now_ns,
		client_identity, watch_identity, cursor, expected_epoch,
		&worker_fake_backend, fake, wire_buffer, &transaction, out_result);
	if(status != REGISTRY_OK) return status;
	return registry_worker_rescan_commit(registry, &worker_fake_backend, fake,
		&transaction);
}

static bool registry_worker_watch_test(void) {
	registry_t registry;
	registry_init(&registry, 200);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	registry_key_t filter = { .name_length = 4, .name = "svc/" };
	uint64_t watch;
	TEST_CHECK(registry_watch_create(&registry, 2, &filter, false, 30, false,
		&watch) == REGISTRY_OK);
	registry_key_t key = test_key(0);
	registry_publish_tx_t publish;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0, 1, 0,
		&publish) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &publish, 40, 41, NULL)
		== REGISTRY_OK);
	worker_fake_t fake = {
		.send_results = { REGISTRY_WORKER_AGAIN, REGISTRY_WORKER_OK,
			REGISTRY_WORKER_OK },
	};
	uint32_t sent;
	TEST_CHECK(registry_worker_drain_watch(&registry, watch,
		&worker_fake_backend, &fake, 4, &sent) == REGISTRY_WORKER_AGAIN
		&& sent == 0 && registry.watches[0].count == 1
		&& registry.watches[0].transport_overflow_pending);
	TEST_CHECK(registry_worker_drain_watch(&registry, watch,
		&worker_fake_backend, &fake, 4, &sent) == REGISTRY_WORKER_OK
		&& sent == 2 && fake.sent_types[1] == REGISTRY_EVENT_OVERFLOW
		&& fake.sent_types[2] == REGISTRY_EVENT_ADDED
		&& registry.watches[0].count == 0);
	fake.send_results[fake.send_calls] = REGISTRY_WORKER_CLOSED;
	TEST_CHECK(registry_unpublish(&registry, 1, &key, 1, 1)
		== REGISTRY_OK);
	TEST_CHECK(registry_worker_drain_watch(&registry, watch,
		&worker_fake_backend, &fake, 1, &sent) == REGISTRY_WORKER_CLOSED
		&& registry.watches[0].occupied);
	return true;
}

typedef struct worker_connect_recheck {
	registry_t *registry;
	uint32_t calls;
} worker_connect_recheck_t;

static void worker_invalidate_connect(void *opaque) {
	worker_connect_recheck_t *context = opaque;
	context->calls++;
	if(context->calls == 1)
		memset(&context->registry->publications[0], 0,
			sizeof(context->registry->publications[0]));
}

static bool registry_worker_connect_test(void) {
	registry_t registry;
	registry_init(&registry, 201);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	registry_key_t key = test_key(0);
	registry_publish_tx_t publish;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0, 1, 0,
		&publish) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &publish, 40, 41, NULL)
		== REGISTRY_OK);
	registry_connect_tx_t connect;
	TEST_CHECK(registry_connect_prepare(&registry, 2, &key, 1, 0, 1,
		&connect) == REGISTRY_OK);
	connect.actual_rights = 0x55;
	connect.actual_flags = 3;
	worker_fake_t fake = { .next_handle = 100 };
	uint64_t handle, generation;
	TEST_CHECK(registry_worker_connect(&registry, &connect,
		&worker_fake_backend, &fake, &handle, &generation) == REGISTRY_OK
		&& handle == 101 && generation == 1 && fake.close_count == 0
		&& fake.branch_sources[0] == 40 && fake.branch_targets[0] == 20
		&& fake.branch_commit_count == 1);
	TEST_CHECK(registry_connect_prepare(&registry, 2, &key, 1, 0, 1,
		&connect) == REGISTRY_OK);
	connect.actual_rights = 0x55;
	fake = (worker_fake_t) { .next_handle = 200, .branch_commit_result = -1 };
	TEST_CHECK(registry_worker_connect(&registry, &connect,
		&worker_fake_backend, &fake, &handle, &generation) == REGISTRY_OK
		&& handle == 201 && generation == 1 && connect.cleanup_pending
		&& !connect.cleanup_rollback && fake.branch_commit_count == 1
		&& fake.branch_rollback_count == 0);
	fake.branch_commit_result = 0;
	TEST_CHECK(registry_worker_connect(&registry, &connect,
		&worker_fake_backend, &fake, &handle, &generation) == REGISTRY_OK
		&& !connect.cleanup_pending && fake.branch_commit_count == 2
		&& fake.branch_rollback_count == 0);
	TEST_CHECK(registry_connect_prepare(&registry, 2, &key, 1, 0, 1,
		&connect) == REGISTRY_OK);
	connect.actual_rights = 0x55;
	worker_connect_recheck_t recheck = { .registry = &registry };
	registry_set_owner_assert(&registry, worker_invalidate_connect, &recheck);
	TEST_CHECK(registry_worker_connect(&registry, &connect,
		&worker_fake_backend, &fake, &handle, &generation)
		== REGISTRY_PROVIDER_DEAD && fake.close_count == 0
		&& fake.branch_rollback_count == 1);

	registry_init(&registry, 201);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0, 1, 0,
		&publish) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &publish, 40, 41, NULL)
		== REGISTRY_OK);
	TEST_CHECK(registry_connect_prepare(&registry, 2, &key, 1, 0, 1,
		&connect) == REGISTRY_OK);
	connect.actual_rights = 0x55;
	fake = (worker_fake_t) { .branch_prepare_result = -1,
		.branch_prepare_returns_ownership = true, .branch_rollback_result = -1 };
	TEST_CHECK(registry_worker_connect(&registry, &connect,
		&worker_fake_backend,
		&fake, &handle, &generation) == REGISTRY_RESOURCE_EXHAUSTED);
	TEST_CHECK(connect.cleanup_pending && connect.cleanup_rollback
		&& connect.active && fake.branch_rollback_count == 1);
	fake.branch_rollback_result = 0;
	TEST_CHECK(registry_worker_connect(&registry, &connect,
		&worker_fake_backend, &fake, &handle, &generation)
		== REGISTRY_RESOURCE_EXHAUSTED && !connect.cleanup_pending
		&& !connect.active && fake.branch_rollback_count == 2);
	return true;
}

static bool registry_worker_rescan_test(void) {
	registry_t registry;
	registry_init(&registry, 202);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	registry_property_t properties[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX] = {0};
	for(unsigned i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX; i++) {
		properties[i].key_length = 2;
		properties[i].key[0] = 'p';
		properties[i].key[1] = (uint8_t)('0' + i);
		properties[i].value_length = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX;
		memset(properties[i].value, 'a' + (int)i,
			sizeof(properties[i].value));
	}
	for(unsigned i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_key_t key = test_key(i);
		registry_publish_tx_t publish;
		TEST_CHECK(registry_publish_prepare_properties(&registry, 1, &key,
			1, (uint16_t)i, properties, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX, i + 1, 0,
			&publish)
			== REGISTRY_OK);
		TEST_CHECK(registry_publish_commit(&registry, &publish, 100 + i,
			200 + i, NULL) == REGISTRY_OK);
	}
	registry_key_t filter = { .name_length = 4, .name = "svc/" };
	uint64_t watch;
	TEST_CHECK(registry_watch_create(&registry, 2, &filter, false, 30, false,
		&watch) == REGISTRY_OK);
	uint8_t wire[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX];
	registry_worker_rescan_result_t result;
	worker_fake_t fake = { .next_handle = 300 };
	TEST_CHECK(worker_fake_rescan(&registry, 100, 2, watch, 0, 202,
		&fake, wire, &result) == REGISTRY_OK
		&& result.record_count == REGISTRY_RESCAN_PAGE
		&& result.wire_size == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX
		&& fake.created_size == ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX
		&& result.next_cursor != 0 && result.client_handle == 302
		&& fake.close_count == 1 && fake.closed[0] == 301
		&& test_read_u16(fake.created_bytes + 6) == 1
		&& test_read_u32(fake.created_bytes + 144)
			== ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX);
	for(unsigned i = 0; i < REGISTRY_RESCAN_PAGE; i++)
		TEST_CHECK(test_read_u32(fake.created_bytes
			+ i * ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE + 148)
			== REGISTRY_RESCAN_PAGE * ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE
				+ i * ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX
					* sizeof(zero_experimental_registry_wire_v1_property_record_t));
	TEST_CHECK(fake.created_bytes[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX - 1] == 0);
	uint64_t cursor = result.next_cursor;
	fake = (worker_fake_t) { .next_handle = 400, .seal_result = -1 };
	TEST_CHECK(worker_fake_rescan(&registry, 101, 2, watch, cursor, 202,
		&fake, wire, &result)
		== REGISTRY_INTERNAL_ERROR && fake.close_count == 1
		&& fake.closed[0] == 401);
	fake = (worker_fake_t) { .next_handle = 500, .branch_prepare_result = -1 };
	TEST_CHECK(worker_fake_rescan(&registry, 102, 2, watch, cursor, 202,
		&fake, wire, &result)
		== REGISTRY_RESOURCE_EXHAUSTED);
	TEST_CHECK(fake.close_count == 1 && fake.closed[0] == 501
		&& fake.close_targets[0] == 0);
	fake = (worker_fake_t) { .next_handle = 600 };
	TEST_CHECK(worker_fake_rescan(&registry, 103, 2, watch, cursor, 202,
		&fake, wire, &result) == REGISTRY_OK
		&& result.next_cursor == 0 && result.client_handle == 602);
	return true;
}

static bool registry_cleanup_and_handle_context_test(void) {
	registry_t registry;
	registry_init(&registry, 203);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	registry_key_t filter = { .name_length = 4, .name = "svc/" };
	uint64_t watch;
	TEST_CHECK(registry_watch_create(&registry, 2, &filter, false, 700, false,
		&watch) == REGISTRY_OK);
	registry_key_t key = test_key(0);
	registry_publish_tx_t publish;
	TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0, 1, 0,
		&publish) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &publish, 100, 101, NULL)
		== REGISTRY_OK);
	registry_rescan_tx_t cursor_tx;
	registry_rescan_page_t page;
	for(unsigned i = 1; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_key_t extra = test_key(i);
		TEST_CHECK(registry_publish_prepare(&registry, 1, &extra, 1, 0, i + 1,
			0, &publish) == REGISTRY_OK);
		TEST_CHECK(registry_publish_commit(&registry, &publish, 100 + i,
			200 + i, NULL) == REGISTRY_OK);
	}
	TEST_CHECK(registry_rescan_prepare(&registry, 1, 2, watch, 0, 203,
		&cursor_tx, &page) == REGISTRY_OK && page.next_cursor != 0);
	TEST_CHECK(registry_rescan_commit(&registry, &cursor_tx) == REGISTRY_OK);

	registry_unenroll_result_t client_cleanup;
	TEST_CHECK(registry_unenroll(&registry, 2, 9, &client_cleanup)
		== REGISTRY_OK
		&& client_cleanup.install_capability_handle == 20
		&& client_cleanup.control_endpoint_handle == 21
		&& client_cleanup.watch_count == 1
		&& client_cleanup.watch_send_handles[0] == 700);
	for(size_t i = 0; i < REGISTRY_MAX_WATCHES; i++)
		TEST_CHECK(!registry.watches[i].occupied);
	for(size_t i = 0; i < REGISTRY_MAX_CURSORS; i++)
		TEST_CHECK(!registry.cursors[i].occupied);

	registry_unenroll_result_t provider_cleanup;
	TEST_CHECK(registry_unenroll(&registry, 1, 9, &provider_cleanup)
		== REGISTRY_OK
		&& provider_cleanup.install_capability_handle == 10
		&& provider_cleanup.control_endpoint_handle == 11
		&& provider_cleanup.publication_count == REGISTRY_MAX_PUBLICATIONS);
	for(unsigned i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		TEST_CHECK(provider_cleanup.publications[i].listener_source_handle
			== 100 + i);
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		TEST_CHECK(registry.publications[i].state == REGISTRY_PUBLICATION_FREE);

	for(unsigned round = 0; round < 4; round++) {
		uint64_t identity = 10 + round;
		TEST_CHECK(registry_enroll(&registry, identity, 1000 + round,
			2000 + round, 1, true) == REGISTRY_OK);
		for(unsigned i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
			registry_key_t restart_key = test_key(i);
			TEST_CHECK(registry_publish_prepare(&registry, identity, &restart_key,
				1, 0, 100 + round * REGISTRY_MAX_PUBLICATIONS + i,
				round == 0 ? 1 : round + 1, &publish) == REGISTRY_OK);
			TEST_CHECK(registry_publish_commit(&registry, &publish, 3000 + i,
				4000 + i, NULL) == REGISTRY_OK);
		}
		TEST_CHECK(registry_unenroll(&registry, identity, 2, &provider_cleanup)
			== REGISTRY_OK
			&& provider_cleanup.publication_count
				== REGISTRY_MAX_PUBLICATIONS);
	}
	return true;
}

static bool registry_reply_failure_transaction_test(void) {
	registry_t registry;
	registry_init(&registry, 204);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	for(unsigned i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_key_t key = test_key(i);
		registry_publish_tx_t publish;
		TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0, i + 1,
			0, &publish) == REGISTRY_OK);
		TEST_CHECK(registry_publish_commit(&registry, &publish, 100 + i,
			200 + i, NULL) == REGISTRY_OK);
	}
	registry_key_t filter = { .name_length = 4, .name = "svc/" };
	uint64_t watch;
	TEST_CHECK(registry_watch_create(&registry, 2, &filter, false, 30, false,
		&watch) == REGISTRY_OK);
	uint8_t wire[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX];
	registry_worker_rescan_result_t result;
	worker_fake_t fake = { .next_handle = 500 };
	TEST_CHECK(worker_fake_rescan(&registry, 1, 2, watch, 0, 204,
		&fake, wire, &result) == REGISTRY_OK);
	uint64_t cursor = result.next_cursor;
	registry_worker_rescan_tx_t transaction;
	fake = (worker_fake_t) { .next_handle = 600 };
	TEST_CHECK(registry_worker_rescan_prepare(&registry, 2, 2, watch, cursor,
		204, &worker_fake_backend, &fake, wire, &transaction, &result)
		== REGISTRY_OK && transaction.active
		&& registry.cursors[transaction.cursor.cursor_slot].next
			== transaction.cursor.start);
	registry_worker_rescan_abort(&registry, &worker_fake_backend, &fake,
		&transaction);
	TEST_CHECK(fake.branch_rollback_count == 1);
	fake = (worker_fake_t) { .next_handle = 650 };
	TEST_CHECK(registry_worker_rescan_prepare(&registry, 2, 2, watch, cursor,
		204, &worker_fake_backend, &fake, wire, &transaction, &result)
		== REGISTRY_OK && transaction.capability_branch != 0);
	registry_worker_rescan_abort(&registry, NULL, &fake, &transaction);
	TEST_CHECK(transaction.active && transaction.rollback_pending
		&& transaction.capability_branch != 0 && fake.branch_rollback_count == 0);
	registry_worker_rescan_abort(&registry, &worker_fake_backend, &fake,
		&transaction);
	TEST_CHECK(!transaction.active && !transaction.rollback_pending
		&& transaction.capability_branch == 0 && fake.branch_rollback_count == 1);
	fake = (worker_fake_t) { .next_handle = 700 };
	TEST_CHECK(registry_worker_rescan_prepare(&registry, 3, 2, watch, cursor,
		204, &worker_fake_backend, &fake, wire, &transaction, &result)
		== REGISTRY_OK && result.record_count == REGISTRY_RESCAN_PAGE);
	TEST_CHECK(registry_worker_rescan_commit(&registry, &worker_fake_backend,
		&fake, &transaction) == REGISTRY_OK
		&& fake.branch_commit_count == 1);
	fake = (worker_fake_t) { .next_handle = 800 };
	TEST_CHECK(registry_worker_rescan_prepare(&registry, 4, 2, watch, 0,
		204, &worker_fake_backend, &fake, wire, &transaction, &result)
		== REGISTRY_OK);
	registry.cursors[transaction.cursor.cursor_slot].occupied = true;
	TEST_CHECK(registry_worker_rescan_commit(&registry, &worker_fake_backend,
		&fake, &transaction) == REGISTRY_STALE_GENERATION
		&& fake.branch_commit_count == 0 && fake.branch_rollback_count == 1);
	memset(&registry.cursors[transaction.cursor.cursor_slot], 0,
		sizeof(registry.cursors[transaction.cursor.cursor_slot]));
	fake = (worker_fake_t) { .next_handle = 850,
		.branch_rollback_result = -1 };
	TEST_CHECK(registry_worker_rescan_prepare(&registry, 5, 2, watch, 0,
		204, &worker_fake_backend, &fake, wire, &transaction, &result)
		== REGISTRY_OK);
	registry.cursors[transaction.cursor.cursor_slot].occupied = true;
	TEST_CHECK(registry_worker_rescan_commit(&registry, &worker_fake_backend,
		&fake, &transaction) == REGISTRY_STALE_GENERATION
		&& transaction.active && transaction.rollback_pending
		&& fake.branch_rollback_count == 1);
	fake.branch_rollback_result = 0;
	TEST_CHECK(registry_worker_rescan_commit(&registry, &worker_fake_backend,
		&fake, &transaction) == REGISTRY_STALE_GENERATION
		&& !transaction.active && !transaction.rollback_pending
		&& fake.branch_rollback_count == 2);
	memset(&registry.cursors[transaction.cursor.cursor_slot], 0,
		sizeof(registry.cursors[transaction.cursor.cursor_slot]));
	fake = (worker_fake_t) { .next_handle = 900, .branch_commit_result = -1 };
	TEST_CHECK(registry_worker_rescan_prepare(&registry, 6, 2, watch, 0,
		204, &worker_fake_backend, &fake, wire, &transaction, &result)
		== REGISTRY_OK);
	uint8_t committed_next = transaction.cursor.end;
	uint16_t committed_slot = transaction.cursor.cursor_slot;
	TEST_CHECK(registry_worker_rescan_commit(&registry, &worker_fake_backend,
		&fake, &transaction) == REGISTRY_OK && transaction.active
		&& registry.cursors[committed_slot].next == committed_next
		&& fake.branch_commit_count == 1 && fake.branch_rollback_count == 0);
	registry_worker_rescan_abort(&registry, &worker_fake_backend, &fake,
		&transaction);
	TEST_CHECK(transaction.active && transaction.cursor_committed
		&& fake.branch_rollback_count == 0);
	fake.branch_commit_result = 0;
	TEST_CHECK(registry_worker_rescan_commit(&registry, &worker_fake_backend,
		&fake, &transaction) == REGISTRY_OK && !transaction.active
		&& fake.branch_commit_count == 2);
	fake = (worker_fake_t) { .next_handle = 950, .close_result = -1 };
	TEST_CHECK(registry_worker_rescan_prepare(&registry, 7, 2, watch, 0,
		204, &worker_fake_backend, &fake, wire, &transaction, &result)
		== REGISTRY_INTERNAL_ERROR && transaction.active
		&& transaction.rollback_pending && transaction.source_handle != 0);
	fake.close_result = 0;
	TEST_CHECK(registry_worker_rescan_commit(&registry, &worker_fake_backend,
		&fake, &transaction) == REGISTRY_INTERNAL_ERROR
		&& !transaction.active && transaction.source_handle == 0);
	return true;
}

static int reply_epipe(const registry_dispatch_output_t *output) {
	(void)output;
	return -SYSCALL_EOBJCLOSED;
}

static bool registry_wire_reply_epipe_test(void) {
	registry_t registry;
	memset(&registry, 0, sizeof(registry));
	registry_init(&registry, 206);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	test_descriptor_buffer_t descriptor;
	zero_experimental_registry_wire_v1_message_header_t message;
	registry_dispatch_completion_t completion = {
		.publication_listener_source_handle = 100,
		.publication_lease_source_handle = 101,
	};
	registry_dispatch_output_t output;
	registry_dispatch_tx_t dispatch;
	size_t descriptor_size = init_publish_descriptor(&descriptor, true);
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH, 90, sizeof(message));
	uint64_t sequence = registry.sequence;
	uint64_t next_incarnation = registry.next_incarnation;
	TEST_CHECK(zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message,
		sizeof(message), descriptor.bytes, descriptor_size, &completion,
		&dispatch, &output) == REGISTRY_OK
		&& dispatch.disposition == REGISTRY_DISPATCH_COMMIT_AFTER_REPLY
		&& registry.publications[0].state == REGISTRY_PUBLICATION_PREPARED
		&& registry.generation_floor[0] == 0 && registry.sequence == sequence);
	TEST_CHECK(reply_epipe(&output) == -SYSCALL_EOBJCLOSED);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(registry.publications[0].state == REGISTRY_PUBLICATION_FREE
		&& registry.generation_floor[0] == 0 && registry.sequence == sequence
		&& registry.next_incarnation == next_incarnation
		&& output.publication_cleanup.listener_source_handle == 100
		&& output.publication_cleanup.lease_source_handle == 101);

	registry_key_t wire_key = {
		.name_length = 8,
		.name = "svc/wire",
	};
	wire_key.interface_id[0] = 0x5a;
	registry_property_t wire_property = {
		.key_length = 4,
		.value_length = 4,
		.key = "mode",
		.value = "fast",
	};
	registry_publish_tx_t publish;
	TEST_CHECK(registry_publish_prepare_properties(&registry, 1, &wire_key,
		1, 3, &wire_property, 1, 0xabc, 0, &publish) == REGISTRY_OK);
	TEST_CHECK(registry_publish_commit(&registry, &publish, 110, 111, NULL)
		== REGISTRY_OK);
	sequence = registry.sequence;
	zero_experimental_registry_wire_v1_unpublish_request_t unpublish;
	memset(&unpublish, 0, sizeof(unpublish));
	init_message(&unpublish.header, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH, 0,
		sizeof(unpublish));
	unpublish.name_length = wire_key.name_length;
	memcpy(unpublish.interface_id, wire_key.interface_id, 16);
	memcpy(unpublish.name, wire_key.name, wire_key.name_length);
	unpublish.generation = 1;
	TEST_CHECK(zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &unpublish,
		sizeof(unpublish), NULL, 0, NULL, &dispatch, &output) == REGISTRY_OK
		&& registry.publications[0].state == REGISTRY_PUBLICATION_LIVE
		&& registry.sequence == sequence);
	TEST_CHECK(reply_epipe(&output) == -SYSCALL_EOBJCLOSED);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(registry.publications[0].state == REGISTRY_PUBLICATION_LIVE
		&& registry.sequence == sequence
		&& output.publication_cleanup.listener_source_handle == 110
		&& output.publication_cleanup.lease_source_handle == 111);

	descriptor_size = init_connect_descriptor(&descriptor, "fast");
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT, 91, sizeof(message));
	completion = (registry_dispatch_completion_t) {
		.client_endpoint_reply_handle = 200,
		.installed_client_branch = 201,
	};
	next_incarnation = registry.next_incarnation;
	TEST_CHECK(zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), descriptor.bytes, descriptor_size, &completion,
		&dispatch, &output) == REGISTRY_OK
		&& dispatch.disposition == REGISTRY_DISPATCH_COMMIT_AFTER_REPLY
		&& output.rollback_required && output.rollback_branch == 201);
	TEST_CHECK(reply_epipe(&output) == -SYSCALL_EOBJCLOSED);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	for(size_t i = 0; i < REGISTRY_MAX_PUBLICATIONS; i++)
		TEST_CHECK(registry.connect_incarnations[i] == 0);
	TEST_CHECK(registry.next_incarnation == next_incarnation);

	memset(&descriptor, 0, sizeof(descriptor));
	zero_experimental_registry_wire_v1_watch_descriptor_t *watch_descriptor = (void *)descriptor.bytes;
	watch_descriptor->header.size = sizeof(*watch_descriptor);
	watch_descriptor->header.version = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION;
	watch_descriptor->prefix_length = 4;
	memcpy(watch_descriptor->prefix, "svc/", 4);
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE, 92, sizeof(message));
	completion = (registry_dispatch_completion_t) {
		.watch_send_handle = 300,
		.client_watch_receive_handle = 301,
	};
	uint64_t next_watch = registry.next_watch_identity;
	TEST_CHECK(zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), descriptor.bytes, sizeof(*watch_descriptor), &completion,
		&dispatch, &output) == REGISTRY_OK
		&& !registry.watches[0].occupied
		&& registry.next_watch_identity == next_watch
		&& output.rollback_required && output.rollback_handle == 300);
	TEST_CHECK(reply_epipe(&output) == -SYSCALL_EOBJCLOSED);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(!registry.watches[0].occupied
		&& registry.next_watch_identity == next_watch);

	registry_key_t filter = { .name_length = 4, .name = "svc/" };
	uint64_t watch;
	TEST_CHECK(registry_watch_create(&registry, 2, &filter, false, 310,
		false, &watch) == REGISTRY_OK);
	for(unsigned i = 1; i < REGISTRY_MAX_PUBLICATIONS; i++) {
		registry_key_t key = test_key(i);
		TEST_CHECK(registry_publish_prepare(&registry, 1, &key, 1, 0,
			i + 1, 0, &publish) == REGISTRY_OK);
		TEST_CHECK(registry_publish_commit(&registry, &publish, 400 + i,
			500 + i, NULL) == REGISTRY_OK);
	}
	registry_rescan_page_t page;
	registry_rescan_tx_t cursor_tx;
	TEST_CHECK(registry_rescan_prepare(&registry, 1, 2, watch, 0, 206,
		&cursor_tx, &page) == REGISTRY_OK && page.next_cursor != 0);
	TEST_CHECK(registry_rescan_commit(&registry, &cursor_tx)
		== REGISTRY_OK);
	uint64_t cursor = page.next_cursor;
	uint16_t cursor_slot = UINT16_MAX;
	for(uint16_t i = 0; i < REGISTRY_MAX_CURSORS; i++)
		if(registry.cursors[i].occupied && registry.cursors[i].identity == cursor)
			cursor_slot = i;
	TEST_CHECK(cursor_slot != UINT16_MAX);
	uint8_t cursor_next = registry.cursors[cursor_slot].next;
	memset(&descriptor, 0, sizeof(descriptor));
	zero_experimental_registry_wire_v1_rescan_descriptor_t *rescan = (void *)descriptor.bytes;
	rescan->header.size = sizeof(*rescan);
	rescan->header.version = ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION;
	rescan->watch_identity = watch;
	rescan->snapshot_cursor = cursor;
	rescan->expected_registry_epoch = 206;
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN, 93, sizeof(message));
	completion = (registry_dispatch_completion_t) {
		.result_slice_reply_handle = 600,
		.result_slice_branch = 601,
		.now_ns = 2,
	};
	TEST_CHECK(zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), descriptor.bytes, sizeof(*rescan), &completion,
		&dispatch, &output) == REGISTRY_OK
		&& registry.cursors[cursor_slot].next == cursor_next
		&& output.rollback_required && output.rollback_branch == 601);
	TEST_CHECK(reply_epipe(&output) == -SYSCALL_EOBJCLOSED);
	zero_experimental_registry_wire_v1_dispatch_abort(&registry, &dispatch);
	TEST_CHECK(registry.cursors[cursor_slot].next == cursor_next);
	return true;
}

static bool registry_wire_handle_context_test(void) {
	registry_t registry;
	registry_init(&registry, 205);
	TEST_CHECK(registry_enroll(&registry, 1, 10, 11, 1, true)
		== REGISTRY_OK);
	TEST_CHECK(registry_enroll(&registry, 2, 20, 21, 1, false)
		== REGISTRY_OK);
	test_descriptor_buffer_t descriptor;
	zero_experimental_registry_wire_v1_message_header_t message;
	registry_dispatch_output_t output;
	registry_dispatch_tx_t dispatch;
	zero_experimental_registry_wire_v1_status_t status;
	size_t descriptor_size = init_publish_descriptor(&descriptor, false);
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH, 90, sizeof(message));
	registry_dispatch_completion_t completion = {
		.publication_listener_source_handle = 100,
		.publication_lease_source_handle = 101,
		.provider_listener_reply_handle = 500,
		.provider_lease_reply_handle = 501,
	};
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 1, &message,
		sizeof(message), descriptor.bytes, descriptor_size, &completion,
		&dispatch, &output);
	TEST_CHECK(status == REGISTRY_OK
		&& zero_experimental_registry_wire_v1_dispatch_commit(&registry, &dispatch) == REGISTRY_OK
		&& registry.publications[0].listener == 100
		&& test_read_u64(output.inline_bytes + 56) == 500
		&& test_read_u64(output.inline_bytes + 64) == 501);

	memset(&descriptor, 0, sizeof(descriptor));
	zero_experimental_registry_wire_v1_watch_descriptor_t *watch_descriptor = (void *)descriptor.bytes;
	watch_descriptor->header.size = sizeof(*watch_descriptor);
	watch_descriptor->header.version = 1;
	watch_descriptor->prefix_length = 4;
	memcpy(watch_descriptor->prefix, "svc/", 4);
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE, 91, sizeof(message));
	completion = (registry_dispatch_completion_t) {
		.watch_send_handle = 600,
		.client_watch_receive_handle = 601,
	};
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), descriptor.bytes, sizeof(*watch_descriptor),
		&completion, &dispatch, &output);
	TEST_CHECK(status == REGISTRY_OK
		&& zero_experimental_registry_wire_v1_dispatch_commit(&registry, &dispatch) == REGISTRY_OK
		&& registry.watches[0].event_endpoint == 600
		&& test_read_u64(output.inline_bytes + 48) == 601);
	uint64_t watch_identity = test_read_u64(output.inline_bytes + 40);
	memset(&descriptor, 0, sizeof(descriptor));
	zero_experimental_registry_wire_v1_rescan_descriptor_t *rescan = (void *)descriptor.bytes;
	rescan->header.size = sizeof(*rescan);
	rescan->header.version = 1;
	rescan->watch_identity = watch_identity;
	rescan->expected_registry_epoch = 205;
	init_message(&message, ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN, 92, sizeof(message));
	completion = (registry_dispatch_completion_t) {
		.result_slice_reply_handle = 800,
		.result_slice_branch = 801,
		.now_ns = 1,
	};
	status = zero_experimental_registry_wire_v1_dispatch_prepare(&registry, 2, &message,
		sizeof(message), descriptor.bytes, sizeof(*rescan), &completion,
		&dispatch, &output);
	TEST_CHECK(status == REGISTRY_OK && output.rescan_commit_required
		&& output.rescan_transaction.active);
	TEST_CHECK(zero_experimental_registry_wire_v1_dispatch_commit(&registry, &dispatch)
		== REGISTRY_OK);
	return true;
}

bool registry_wire_v1_and_core_test(void) {
	return registry_transaction_test() && registry_watch_test()
		&& supervisor_test() && registry_wire_malformed_test()
		&& registry_wire_dispatch_test() && registry_wire_watch_rescan_test()
		&& registry_aba_test() && registry_generation_poisoning_test()
		&& registry_rescan_transaction_test()
		&& registry_dispatch_rollback_test()
		&& registry_canonical_identity_test()
		&& registry_worker_watch_test() && registry_worker_connect_test()
		&& registry_worker_rescan_test()
		&& registry_cleanup_and_handle_context_test()
		&& registry_reply_failure_transaction_test()
		&& registry_wire_reply_epipe_test()
		&& registry_wire_handle_context_test();
}
