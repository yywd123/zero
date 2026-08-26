#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zero/base.h>

#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_FORMAT_VERSION 1U

#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX 96U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX 8U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX 24U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX 32U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX 256U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_MAX 4096U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_MAGIC 0x5a524547U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROTOCOL_VERSION 1U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_VERSION 1U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_INCLUDE_EXISTING ZERO_BIT64(0)
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_SNAPSHOT_RECORD_STRIDE 192U
#define ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESULT_MAX 5632U

typedef enum zero_experimental_registry_wire_v1_opcode {
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH = 1,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PUBLISH_REPLY = 2,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH = 3,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_UNPUBLISH_REPLY = 4,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT = 5,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_CONNECT_REPLY = 6,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_CREATE = 7,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_REPLY = 8,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_WATCH_EVENT = 9,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN = 10,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESCAN_REPLY = 11,
} zero_experimental_registry_wire_v1_opcode_t;

typedef enum zero_experimental_registry_wire_v1_status {
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OK = 0,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INVALID_ARGUMENT = 1,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_AUTHORIZED = 2,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_FOUND = 3,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_ALREADY_EXISTS = 4,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NOT_SUPPORTED = 5,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_RESOURCE_EXHAUSTED = 6,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_STALE_GENERATION = 7,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROVIDER_DEAD = 8,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_OVERFLOW_REQUIRED = 9,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INTERNAL_ERROR = 10,
} zero_experimental_registry_wire_v1_status_t;

typedef struct zero_experimental_registry_wire_v1_message_header {
	uint32_t magic;
	uint16_t version;
	uint16_t opcode;
	uint32_t size;
	uint32_t flags;
	uint64_t request_id;
	uint64_t descriptor_handle;
} zero_experimental_registry_wire_v1_message_header_t;

typedef struct zero_experimental_registry_wire_v1_descriptor_header {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
} zero_experimental_registry_wire_v1_descriptor_header_t;

typedef struct zero_experimental_registry_wire_v1_property_record {
	uint8_t key_length;
	uint8_t value_length;
	uint16_t flags;
	uint8_t key[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX];
	uint8_t value[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX];
	uint32_t reserved;
} zero_experimental_registry_wire_v1_property_record_t;

typedef struct zero_experimental_registry_wire_v1_publish_descriptor {
	zero_experimental_registry_wire_v1_descriptor_header_t header;
	uint8_t name_length;
	uint8_t property_count;
	uint16_t major;
	uint16_t minor;
	uint16_t reserved1;
	uint8_t interface_id[16];
	uint8_t name[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX];
	uint32_t listener_queue_depth;
	uint32_t maximum_inline_bytes;
	uint32_t maximum_queued_inline_bytes;
	uint32_t reserved2;
	uint64_t provider_nonce;
	uint64_t expected_previous_generation;
	uint32_t properties_offset;
	uint32_t reserved3;
	uint64_t reserved4[2];
} zero_experimental_registry_wire_v1_publish_descriptor_t;

typedef struct zero_experimental_registry_wire_v1_connect_descriptor {
	zero_experimental_registry_wire_v1_descriptor_header_t header;
	uint8_t name_length;
	uint8_t property_count;
	uint16_t major;
	uint16_t minimum_minor;
	uint16_t reserved1;
	uint8_t interface_id[16];
	uint8_t name[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX];
	uint64_t requested_endpoint_rights;
	uint32_t requested_capability_flags;
	uint32_t reserved2;
	uint64_t minimum_generation;
	uint64_t reserved3;
	uint32_t properties_offset;
	uint32_t reserved4;
	uint64_t reserved5[2];
} zero_experimental_registry_wire_v1_connect_descriptor_t;

typedef struct zero_experimental_registry_wire_v1_watch_descriptor {
	zero_experimental_registry_wire_v1_descriptor_header_t header;
	uint8_t prefix_length;
	uint8_t interface_present;
	uint16_t reserved1;
	uint8_t interface_id[16];
	uint8_t prefix[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX];
	uint32_t watch_flags;
	uint8_t reserved2[24];
} zero_experimental_registry_wire_v1_watch_descriptor_t;

typedef struct zero_experimental_registry_wire_v1_rescan_descriptor {
	zero_experimental_registry_wire_v1_descriptor_header_t header;
	uint64_t watch_identity;
	uint64_t snapshot_cursor;
	uint64_t expected_registry_epoch;
	uint64_t reserved1;
} zero_experimental_registry_wire_v1_rescan_descriptor_t;

typedef struct zero_experimental_registry_wire_v1_unpublish_request {
	zero_experimental_registry_wire_v1_message_header_t header;
	uint8_t name_length;
	uint8_t reserved0[7];
	uint8_t interface_id[16];
	uint8_t name[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX];
	uint64_t generation;
} zero_experimental_registry_wire_v1_unpublish_request_t;

typedef enum zero_experimental_registry_wire_v1_event_type {
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_ADDED = 1,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_REMOVED = 2,
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_EVENT_OVERFLOW = 3,
} zero_experimental_registry_wire_v1_event_type_t;

typedef struct zero_experimental_registry_wire_v1_event {
	uint8_t name_length;
	uint8_t interface_id[16];
	char name[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX];
	uint64_t generation;
	uint64_t sequence;
	uint16_t type;
	uint16_t remove_reason;
	uint16_t major;
	uint16_t minor;
} zero_experimental_registry_wire_v1_event_t;

static_assert(sizeof(zero_experimental_registry_wire_v1_message_header_t) == 32);
static_assert(alignof(zero_experimental_registry_wire_v1_message_header_t) == 8);
static_assert(offsetof(zero_experimental_registry_wire_v1_message_header_t,
	request_id) == 16);
static_assert(sizeof(zero_experimental_registry_wire_v1_descriptor_header_t) == 16);
static_assert(sizeof(zero_experimental_registry_wire_v1_property_record_t) == 64);
static_assert(offsetof(zero_experimental_registry_wire_v1_property_record_t,
	value) == 28);
static_assert(sizeof(zero_experimental_registry_wire_v1_publish_descriptor_t) == 192);
static_assert(offsetof(zero_experimental_registry_wire_v1_publish_descriptor_t,
	interface_id) == 24);
static_assert(offsetof(zero_experimental_registry_wire_v1_publish_descriptor_t,
	properties_offset) == 168);
static_assert(sizeof(zero_experimental_registry_wire_v1_connect_descriptor_t) == 192);
static_assert(offsetof(zero_experimental_registry_wire_v1_connect_descriptor_t,
	requested_endpoint_rights) == 136);
static_assert(offsetof(zero_experimental_registry_wire_v1_connect_descriptor_t,
	properties_offset) == 168);
static_assert(sizeof(zero_experimental_registry_wire_v1_watch_descriptor_t) == 160);
static_assert(offsetof(zero_experimental_registry_wire_v1_watch_descriptor_t,
	watch_flags) == 132);
static_assert(sizeof(zero_experimental_registry_wire_v1_rescan_descriptor_t) == 48);
static_assert(sizeof(zero_experimental_registry_wire_v1_unpublish_request_t) == 160);
static_assert(offsetof(zero_experimental_registry_wire_v1_unpublish_request_t,
	generation) == 152);
