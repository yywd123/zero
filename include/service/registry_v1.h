#pragma once

#define REGISTRY_V1_MAX_ENROLLMENTS 16U
#define REGISTRY_V1_MAX_PUBLICATIONS 16U
#define REGISTRY_V1_MAX_WATCHES 8U
#define REGISTRY_V1_WATCH_QUEUE_DEPTH 16U
#define REGISTRY_V1_MAX_CURSORS 4U
#define REGISTRY_V1_RESCAN_PAGE 8U
#define REGISTRY_V1_NAME_MAX 96U
#define REGISTRY_V1_PROPERTY_MAX 8U
#define REGISTRY_V1_PROPERTY_KEY_MAX 24U
#define REGISTRY_V1_PROPERTY_VALUE_MAX 32U
#define REGISTRY_V1_INLINE_MAX 256U
#define REGISTRY_V1_DESCRIPTOR_MAX 4096U
#define REGISTRY_V1_MAGIC 0x5a524547U
#define REGISTRY_V1_PROTOCOL_VERSION 1U
#define REGISTRY_V1_DESCRIPTOR_VERSION 1U
#define REGISTRY_V1_WATCH_INCLUDE_EXISTING BIT(0)
#define REGISTRY_V1_SNAPSHOT_RECORD_STRIDE 192U
#define REGISTRY_V1_RESULT_WIRE_MAX \
	(REGISTRY_V1_RESCAN_PAGE * (REGISTRY_V1_SNAPSHOT_RECORD_STRIDE \
		+ REGISTRY_V1_PROPERTY_MAX * sizeof(registry_v1_property_record_t)))

typedef enum registry_v1_opcode {
	REGISTRY_V1_PUBLISH = 1,
	REGISTRY_V1_PUBLISH_REPLY = 2,
	REGISTRY_V1_UNPUBLISH = 3,
	REGISTRY_V1_UNPUBLISH_REPLY = 4,
	REGISTRY_V1_CONNECT = 5,
	REGISTRY_V1_CONNECT_REPLY = 6,
	REGISTRY_V1_WATCH_CREATE = 7,
	REGISTRY_V1_WATCH_REPLY = 8,
	REGISTRY_V1_WATCH_EVENT = 9,
	REGISTRY_V1_RESCAN = 10,
	REGISTRY_V1_RESCAN_REPLY = 11,
} registry_v1_opcode_t;

typedef enum registry_v1_status {
	REGISTRY_V1_OK = 0,
	REGISTRY_V1_INVALID_ARGUMENT = 1,
	REGISTRY_V1_NOT_AUTHORIZED = 2,
	REGISTRY_V1_NOT_FOUND = 3,
	REGISTRY_V1_ALREADY_EXISTS = 4,
	REGISTRY_V1_NOT_SUPPORTED = 5,
	REGISTRY_V1_RESOURCE_EXHAUSTED = 6,
	REGISTRY_V1_STALE_GENERATION = 7,
	REGISTRY_V1_PROVIDER_DEAD = 8,
	REGISTRY_V1_OVERFLOW_REQUIRED = 9,
	REGISTRY_V1_INTERNAL_ERROR = 10,
} registry_v1_status_t;

typedef struct registry_v1_message_header {
	uint32_t magic;
	uint16_t version;
	uint16_t opcode;
	uint32_t size;
	uint32_t flags;
	uint64_t request_id;
	uint64_t descriptor_handle;
} registry_v1_message_header_t;

typedef struct registry_v1_descriptor_header {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
} registry_v1_descriptor_header_t;

typedef struct registry_v1_property_record {
	uint8_t key_length;
	uint8_t value_length;
	uint16_t flags;
	uint8_t key[REGISTRY_V1_PROPERTY_KEY_MAX];
	uint8_t value[REGISTRY_V1_PROPERTY_VALUE_MAX];
	uint32_t reserved;
} registry_v1_property_record_t;

typedef struct registry_v1_publish_descriptor {
	registry_v1_descriptor_header_t header;
	uint8_t name_length;
	uint8_t property_count;
	uint16_t major;
	uint16_t minor;
	uint16_t reserved1;
	uint8_t interface_id[16];
	uint8_t name[REGISTRY_V1_NAME_MAX];
	uint32_t listener_queue_depth;
	uint32_t maximum_inline_bytes;
	uint32_t maximum_queued_inline_bytes;
	uint32_t reserved2;
	uint64_t provider_nonce;
	uint64_t expected_previous_generation;
	uint32_t properties_offset;
	uint32_t reserved3;
	uint64_t reserved4[2];
} registry_v1_publish_descriptor_t;

typedef struct registry_v1_connect_descriptor {
	registry_v1_descriptor_header_t header;
	uint8_t name_length;
	uint8_t property_count;
	uint16_t major;
	uint16_t minimum_minor;
	uint16_t reserved1;
	uint8_t interface_id[16];
	uint8_t name[REGISTRY_V1_NAME_MAX];
	uint64_t requested_endpoint_rights;
	uint32_t requested_capability_flags;
	uint32_t reserved2;
	uint64_t minimum_generation;
	uint64_t reserved3;
	uint32_t properties_offset;
	uint32_t reserved4;
	uint64_t reserved5[2];
} registry_v1_connect_descriptor_t;

typedef struct registry_v1_watch_descriptor {
	registry_v1_descriptor_header_t header;
	uint8_t prefix_length;
	uint8_t interface_present;
	uint16_t reserved1;
	uint8_t interface_id[16];
	uint8_t prefix[REGISTRY_V1_NAME_MAX];
	uint32_t watch_flags;
	uint8_t reserved2[24];
} registry_v1_watch_descriptor_t;

typedef struct registry_v1_rescan_descriptor {
	registry_v1_descriptor_header_t header;
	uint64_t watch_identity;
	uint64_t snapshot_cursor;
	uint64_t expected_registry_epoch;
	uint64_t reserved1;
} registry_v1_rescan_descriptor_t;

typedef struct registry_v1_unpublish_request {
	registry_v1_message_header_t header;
	uint8_t name_length;
	uint8_t reserved0[7];
	uint8_t interface_id[16];
	uint8_t name[REGISTRY_V1_NAME_MAX];
	uint64_t generation;
} registry_v1_unpublish_request_t;

static_assert(sizeof(registry_v1_message_header_t) == 32);
static_assert(alignof(registry_v1_message_header_t) == 8);
static_assert(offsetof(registry_v1_message_header_t, request_id) == 16);
static_assert(sizeof(registry_v1_descriptor_header_t) == 16);
static_assert(sizeof(registry_v1_property_record_t) == 64);
static_assert(offsetof(registry_v1_property_record_t, value) == 28);
static_assert(REGISTRY_V1_RESULT_WIRE_MAX == 5632);
static_assert(sizeof(registry_v1_publish_descriptor_t) == 192);
static_assert(offsetof(registry_v1_publish_descriptor_t, interface_id) == 24);
static_assert(offsetof(registry_v1_publish_descriptor_t, properties_offset) == 168);
static_assert(sizeof(registry_v1_connect_descriptor_t) == 192);
static_assert(offsetof(registry_v1_connect_descriptor_t,
	requested_endpoint_rights) == 136);
static_assert(offsetof(registry_v1_connect_descriptor_t, properties_offset) == 168);
static_assert(sizeof(registry_v1_watch_descriptor_t) == 160);
static_assert(offsetof(registry_v1_watch_descriptor_t, watch_flags) == 132);
static_assert(sizeof(registry_v1_rescan_descriptor_t) == 48);
static_assert(sizeof(registry_v1_unpublish_request_t) == 160);
static_assert(offsetof(registry_v1_unpublish_request_t, generation) == 152);

typedef struct registry_v1_key {
	uint8_t name_length;
	uint8_t interface_id[16];
	char name[REGISTRY_V1_NAME_MAX];
} registry_v1_key_t;

typedef struct registry_v1_property {
	uint8_t key_length;
	uint8_t value_length;
	uint8_t key[REGISTRY_V1_PROPERTY_KEY_MAX];
	uint8_t value[REGISTRY_V1_PROPERTY_VALUE_MAX];
} registry_v1_property_t;

typedef struct registry_v1_enrollment {
	uint64_t identity;
	uint64_t install_capability;
	uint64_t control_endpoint;
	uint32_t policy_class;
	bool provider;
	bool occupied;
} registry_v1_enrollment_t;

typedef enum registry_v1_publication_state {
	REGISTRY_V1_PUBLICATION_FREE,
	REGISTRY_V1_PUBLICATION_PREPARED,
	REGISTRY_V1_PUBLICATION_LIVE,
	REGISTRY_V1_PUBLICATION_REMOVING,
} registry_v1_publication_state_t;

typedef struct registry_v1_publication {
	registry_v1_key_t key;
	uint64_t provider_identity;
	uint64_t provider_nonce;
	uint64_t listener;
	uint64_t lease;
	uint64_t generation;
	uint64_t sequence;
	uint64_t incarnation;
	uint16_t major;
	uint16_t minor;
	uint8_t property_count;
	registry_v1_property_t properties[REGISTRY_V1_PROPERTY_MAX];
	registry_v1_publication_state_t state;
} registry_v1_publication_t;

typedef struct registry_v1_publication_cleanup {
	uint64_t listener_source_handle;
	uint64_t lease_source_handle;
} registry_v1_publication_cleanup_t;

typedef struct registry_v1_unenroll_result {
	uint64_t install_capability_handle;
	uint64_t control_endpoint_handle;
	registry_v1_publication_cleanup_t publications[REGISTRY_V1_MAX_PUBLICATIONS];
	uint64_t watch_send_handles[REGISTRY_V1_MAX_WATCHES];
	uint8_t publication_count;
	uint8_t watch_count;
} registry_v1_unenroll_result_t;

typedef struct registry_v1_publish_tx {
	uint16_t slot;
	uint64_t provider_identity;
	uint64_t generation;
	uint64_t incarnation;
	bool active;
} registry_v1_publish_tx_t;

typedef struct registry_v1_unpublish_tx {
	uint16_t slot;
	uint16_t reason;
	uint64_t provider_identity;
	uint64_t generation;
	uint64_t publication_incarnation;
	bool active;
} registry_v1_unpublish_tx_t;

typedef struct registry_v1_connect_tx {
	uint16_t slot;
	uint16_t transaction_slot;
	uint64_t client_identity;
	uint64_t generation;
	uint64_t listener;
	uint64_t publication_incarnation;
	uint64_t incarnation;
	uint64_t actual_rights;
	uint32_t actual_flags;
	uint16_t selected_major;
	uint16_t selected_minor;
	uint64_t cleanup_branch;
	registry_v1_status_t cleanup_status;
	bool cleanup_rollback;
	bool cleanup_pending;
	bool active;
} registry_v1_connect_tx_t;

typedef struct registry_v1_watch_create_tx {
	registry_v1_key_t filter;
	uint16_t slot;
	uint64_t client_identity;
	uint64_t event_endpoint;
	uint64_t identity;
	uint64_t previous_next_watch_identity;
	bool interface_present;
	bool include_existing;
	bool active;
} registry_v1_watch_create_tx_t;

typedef enum registry_v1_event_type {
	REGISTRY_V1_EVENT_ADDED = 1,
	REGISTRY_V1_EVENT_REMOVED = 2,
	REGISTRY_V1_EVENT_OVERFLOW = 3,
} registry_v1_event_type_t;

typedef struct registry_v1_event {
	registry_v1_key_t key;
	uint64_t generation;
	uint64_t sequence;
	uint16_t type;
	uint16_t remove_reason;
	uint16_t major;
	uint16_t minor;
} registry_v1_event_t;

typedef struct registry_v1_watch {
	uint64_t identity;
	uint64_t client_identity;
	uint64_t event_endpoint;
	registry_v1_key_t filter;
	registry_v1_event_t queue[REGISTRY_V1_WATCH_QUEUE_DEPTH];
	uint8_t head;
	uint8_t count;
	bool interface_present;
	bool overflow_pending;
	uint64_t overflow_from_sequence;
	bool transport_overflow_pending;
	uint64_t transport_overflow_sequence;
	bool occupied;
} registry_v1_watch_t;

typedef struct registry_v1_snapshot_record {
	registry_v1_key_t key;
	uint64_t generation;
	uint64_t provider_nonce;
	uint64_t sequence;
	uint64_t epoch;
	uint16_t major;
	uint16_t minor;
	uint8_t property_count;
	registry_v1_property_t properties[REGISTRY_V1_PROPERTY_MAX];
} registry_v1_snapshot_record_t;

typedef struct registry_v1_cursor {
	uint64_t identity;
	uint64_t watch_identity;
	uint64_t snapshot_sequence;
	uint64_t expiry_ns;
	uint64_t incarnation;
	uint8_t count;
	uint8_t next;
	registry_v1_snapshot_record_t records[REGISTRY_V1_MAX_PUBLICATIONS];
	bool occupied;
} registry_v1_cursor_t;

typedef struct registry_v1_rescan_tx {
	registry_v1_cursor_t staged_cursor;
	uint16_t cursor_slot;
	uint8_t start;
	uint8_t end;
	uint64_t cursor_incarnation;
	uint64_t previous_next_cursor_identity;
	uint64_t previous_next_incarnation;
	bool new_cursor;
	bool active;
} registry_v1_rescan_tx_t;

typedef void (*registry_v1_owner_assert_fn)(void *context);

typedef struct registry_v1 {
	registry_v1_enrollment_t enrollments[REGISTRY_V1_MAX_ENROLLMENTS];
	registry_v1_publication_t publications[REGISTRY_V1_MAX_PUBLICATIONS];
	registry_v1_watch_t watches[REGISTRY_V1_MAX_WATCHES];
	registry_v1_cursor_t cursors[REGISTRY_V1_MAX_CURSORS];
	uint64_t connect_incarnations[REGISTRY_V1_MAX_PUBLICATIONS];
	uint64_t generation_floor[REGISTRY_V1_MAX_PUBLICATIONS];
	registry_v1_key_t generation_keys[REGISTRY_V1_MAX_PUBLICATIONS];
	bool generation_key_used[REGISTRY_V1_MAX_PUBLICATIONS];
	uint64_t epoch;
	uint64_t sequence;
	uint64_t next_watch_identity;
	uint64_t next_cursor_identity;
	uint64_t next_incarnation;
	registry_v1_owner_assert_fn owner_assert;
	void *owner_assert_context;
	bool failed;
} registry_v1_t;

typedef struct registry_v1_rescan_page {
	registry_v1_snapshot_record_t records[REGISTRY_V1_RESCAN_PAGE];
	uint32_t count;
	uint64_t snapshot_sequence;
	uint64_t next_cursor;
	uint64_t epoch;
} registry_v1_rescan_page_t;

void registry_v1_init(registry_v1_t *registry, uint64_t epoch);
void registry_v1_set_owner_assert(registry_v1_t *registry,
	registry_v1_owner_assert_fn owner_assert, void *context);
registry_v1_status_t registry_v1_enroll(registry_v1_t *registry,
	uint64_t identity, uint64_t install_capability, uint64_t control_endpoint,
	uint32_t policy_class, bool provider);
registry_v1_status_t registry_v1_unenroll(registry_v1_t *registry,
	uint64_t identity, uint16_t publication_reason,
	registry_v1_unenroll_result_t *out_result);
registry_v1_status_t registry_v1_publish_prepare(registry_v1_t *registry,
	uint64_t provider_identity, const registry_v1_key_t *key, uint16_t major,
	uint16_t minor, uint64_t provider_nonce, uint64_t expected_generation,
	registry_v1_publish_tx_t *transaction);
registry_v1_status_t registry_v1_publish_prepare_properties(
	registry_v1_t *registry, uint64_t provider_identity,
	const registry_v1_key_t *key, uint16_t major, uint16_t minor,
	const registry_v1_property_t *properties, uint8_t property_count,
	uint64_t provider_nonce, uint64_t expected_generation,
	registry_v1_publish_tx_t *transaction);
registry_v1_status_t registry_v1_publish_commit(registry_v1_t *registry,
	registry_v1_publish_tx_t *transaction, uint64_t listener, uint64_t lease,
	uint64_t *out_generation);
void registry_v1_publish_abort(registry_v1_t *registry,
	registry_v1_publish_tx_t *transaction);
registry_v1_status_t registry_v1_unpublish(registry_v1_t *registry,
	uint64_t provider_identity, const registry_v1_key_t *key,
	uint64_t generation, uint16_t reason);
registry_v1_status_t registry_v1_unpublish_collect(registry_v1_t *registry,
	uint64_t provider_identity, const registry_v1_key_t *key,
	uint64_t generation, uint16_t reason,
	registry_v1_publication_cleanup_t *out_cleanup);
registry_v1_status_t registry_v1_unpublish_prepare(registry_v1_t *registry,
	uint64_t provider_identity, const registry_v1_key_t *key,
	uint64_t generation, uint16_t reason,
	registry_v1_unpublish_tx_t *transaction,
	registry_v1_publication_cleanup_t *out_cleanup);
registry_v1_status_t registry_v1_unpublish_commit(registry_v1_t *registry,
	registry_v1_unpublish_tx_t *transaction);
void registry_v1_unpublish_abort(registry_v1_t *registry,
	registry_v1_unpublish_tx_t *transaction);
void registry_v1_provider_dead(registry_v1_t *registry,
	uint64_t provider_identity, uint16_t reason);
registry_v1_status_t registry_v1_provider_dead_collect(registry_v1_t *registry,
	uint64_t provider_identity, uint16_t reason,
	registry_v1_publication_cleanup_t out_cleanup[REGISTRY_V1_MAX_PUBLICATIONS],
	uint8_t *out_count);
registry_v1_status_t registry_v1_connect_prepare(registry_v1_t *registry,
	uint64_t client_identity, const registry_v1_key_t *key, uint16_t major,
	uint16_t minimum_minor, uint64_t minimum_generation,
	registry_v1_connect_tx_t *transaction);
registry_v1_status_t registry_v1_connect_prepare_properties(
	registry_v1_t *registry, uint64_t client_identity,
	const registry_v1_key_t *key, uint16_t major, uint16_t minimum_minor,
	const registry_v1_property_t *properties, uint8_t property_count,
	uint64_t minimum_generation, registry_v1_connect_tx_t *transaction);
registry_v1_status_t registry_v1_connect_commit(registry_v1_t *registry,
	registry_v1_connect_tx_t *transaction, uint64_t installed_handle,
	uint64_t *out_handle, uint64_t *out_generation);
void registry_v1_connect_abort(registry_v1_t *registry,
	registry_v1_connect_tx_t *transaction);
registry_v1_status_t registry_v1_watch_create(registry_v1_t *registry,
	uint64_t client_identity, const registry_v1_key_t *filter,
	bool interface_present, uint64_t event_endpoint, bool include_existing,
	uint64_t *out_watch_identity);
registry_v1_status_t registry_v1_watch_create_prepare(registry_v1_t *registry,
	uint64_t client_identity, const registry_v1_key_t *filter,
	bool interface_present, uint64_t event_endpoint, bool include_existing,
	registry_v1_watch_create_tx_t *transaction,
	uint64_t *out_watch_identity);
registry_v1_status_t registry_v1_watch_create_commit(registry_v1_t *registry,
	registry_v1_watch_create_tx_t *transaction);
void registry_v1_watch_create_abort(registry_v1_t *registry,
	registry_v1_watch_create_tx_t *transaction);
registry_v1_status_t registry_v1_watch_pop(registry_v1_t *registry,
	uint64_t client_identity, uint64_t watch_identity,
	registry_v1_event_t *out_event);
registry_v1_status_t registry_v1_rescan_prepare(registry_v1_t *registry,
	uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
	uint64_t cursor, uint64_t expected_epoch, registry_v1_rescan_tx_t *transaction,
	registry_v1_rescan_page_t *out_page);
registry_v1_status_t registry_v1_rescan_commit(registry_v1_t *registry,
	registry_v1_rescan_tx_t *transaction);
void registry_v1_rescan_abort(registry_v1_t *registry,
	registry_v1_rescan_tx_t *transaction);
registry_v1_status_t registry_v1_rescan(registry_v1_t *registry,
	uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
	uint64_t cursor, uint64_t expected_epoch, registry_v1_rescan_page_t *out_page);

typedef struct registry_v1_dispatch_completion {
	uint64_t publication_listener_source_handle;
	uint64_t publication_lease_source_handle;
	uint64_t provider_listener_reply_handle;
	uint64_t provider_lease_reply_handle;
	uint64_t watch_send_handle;
	uint64_t client_watch_receive_handle;
	uint64_t installed_client_branch;
	uint64_t result_slice_branch;
	/* Compatibility fields for the existing integration harness. */
	uint64_t listener_handle;
	uint64_t lease_handle;
	uint64_t installed_client_handle;
	uint64_t watch_endpoint_handle;
	uint64_t result_slice_handle;
	uint64_t now_ns;
	bool result_slice_delivered;
} registry_v1_dispatch_completion_t;

typedef struct registry_v1_dispatch_output {
	uint8_t inline_bytes[REGISTRY_V1_INLINE_MAX];
	uint32_t inline_size;
	registry_v1_status_t status;
	uint16_t opcode;
	bool close_descriptor;
	bool rollback_required;
	uint64_t rollback_handle;
	uint64_t rollback_branch;
	registry_v1_publication_cleanup_t publication_cleanup;
	registry_v1_rescan_tx_t rescan_transaction;
	bool rescan_commit_required;
	uint64_t actual_endpoint_rights;
	uint32_t actual_capability_flags;
	uint16_t actual_major;
	uint16_t actual_minor;
} registry_v1_dispatch_output_t;

typedef enum registry_v1_dispatch_disposition {
	REGISTRY_V1_DISPATCH_NONE = 0,
	REGISTRY_V1_DISPATCH_COMMIT_AFTER_REPLY = 1,
	REGISTRY_V1_DISPATCH_ROLLBACK = 2,
} registry_v1_dispatch_disposition_t;

typedef struct registry_v1_dispatch_tx {
	registry_v1_publish_tx_t publish;
	registry_v1_unpublish_tx_t unpublish;
	registry_v1_connect_tx_t connect;
	registry_v1_watch_create_tx_t watch;
	registry_v1_rescan_tx_t rescan;
	uint64_t listener;
	uint64_t lease;
	uint64_t installed_client_handle;
	uint64_t previous_next_incarnation;
	uint16_t opcode;
	registry_v1_dispatch_disposition_t disposition;
	bool active;
} registry_v1_dispatch_tx_t;

registry_v1_status_t registry_v1_parse_publish_descriptor(
	const void *snapshot, size_t snapshot_size, registry_v1_key_t *out_key,
	uint16_t *out_major, uint16_t *out_minor,
	registry_v1_property_t out_properties[REGISTRY_V1_PROPERTY_MAX],
	uint8_t *out_property_count, uint64_t *out_provider_nonce,
	uint64_t *out_expected_generation, uint32_t *out_listener_queue_depth,
	uint32_t *out_maximum_inline_bytes,
	uint32_t *out_maximum_queued_inline_bytes);
registry_v1_status_t registry_v1_serialize_publish_descriptor(
	const registry_v1_key_t *key, uint16_t major, uint16_t minor,
	const registry_v1_property_t *properties, uint8_t property_count,
	uint32_t listener_queue_depth, uint32_t maximum_inline_bytes,
	uint32_t maximum_queued_inline_bytes, uint64_t provider_nonce,
	uint64_t expected_generation, void *out_descriptor, size_t out_capacity,
	size_t *out_size);
registry_v1_status_t registry_v1_parse_connect_descriptor(
	const void *snapshot, size_t snapshot_size, registry_v1_key_t *out_key,
	uint16_t *out_major, uint16_t *out_minimum_minor,
	registry_v1_property_t out_properties[REGISTRY_V1_PROPERTY_MAX],
	uint8_t *out_property_count, uint64_t *out_minimum_generation);
registry_v1_status_t registry_v1_serialize_connect_descriptor(
	const registry_v1_key_t *key, uint16_t major, uint16_t minimum_minor,
	const registry_v1_property_t *properties, uint8_t property_count,
	uint64_t requested_endpoint_rights, uint32_t requested_capability_flags,
	uint64_t minimum_generation, void *out_descriptor, size_t out_capacity,
	size_t *out_size);
registry_v1_status_t registry_v1_parse_watch_descriptor(
	const void *snapshot, size_t snapshot_size, registry_v1_key_t *out_filter,
	bool *out_interface_present, bool *out_include_existing);
registry_v1_status_t registry_v1_serialize_watch_descriptor(
	const registry_v1_key_t *filter, bool interface_present,
	bool include_existing, void *out_descriptor, size_t out_capacity,
	size_t *out_size);
registry_v1_status_t registry_v1_parse_rescan_descriptor(
	const void *snapshot, size_t snapshot_size, uint64_t *out_watch_identity,
	uint64_t *out_cursor, uint64_t *out_expected_epoch);
registry_v1_status_t registry_v1_serialize_rescan_descriptor(
	uint64_t watch_identity, uint64_t cursor, uint64_t expected_epoch,
	void *out_descriptor, size_t out_capacity, size_t *out_size);
registry_v1_status_t registry_v1_serialize_watch_event(
	const registry_v1_event_t *event, uint64_t request_id,
	uint8_t out_inline[REGISTRY_V1_INLINE_MAX], uint32_t *out_size);
/* Compatibility helper: prepares and commits before returning the reply. */
registry_v1_status_t registry_v1_dispatch(registry_v1_t *registry,
	uint64_t enrollment_identity, const void *inline_message,
	size_t inline_size, const void *descriptor_snapshot,
	size_t descriptor_size, const registry_v1_dispatch_completion_t *completion,
	registry_v1_dispatch_output_t *out);
registry_v1_status_t registry_v1_dispatch_prepare(registry_v1_t *registry,
	uint64_t enrollment_identity, const void *inline_message,
	size_t inline_size, const void *descriptor_snapshot,
	size_t descriptor_size, const registry_v1_dispatch_completion_t *completion,
	registry_v1_dispatch_tx_t *transaction,
	registry_v1_dispatch_output_t *out);
registry_v1_status_t registry_v1_dispatch_commit(registry_v1_t *registry,
	registry_v1_dispatch_tx_t *transaction);
void registry_v1_dispatch_abort(registry_v1_t *registry,
	registry_v1_dispatch_tx_t *transaction);

enum registry_v1_worker_result {
	REGISTRY_V1_WORKER_OK = 0,
	REGISTRY_V1_WORKER_AGAIN = 1,
	REGISTRY_V1_WORKER_CLOSED = 2,
	REGISTRY_V1_WORKER_FAILED = 3,
};

typedef struct registry_v1_worker_backend {
	int (*endpoint_send)(void *context, uint64_t endpoint_handle,
		const void *inline_bytes, uint32_t inline_size);
	int (*capability_derive)(void *context, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t rights, uint32_t flags,
		uint64_t *out_target_handle);
	int (*capability_close)(void *context, uint64_t target_install_capability,
		uint64_t handle);
	int (*capability_branch_prepare)(void *context, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t rights, uint32_t flags,
		uint64_t *out_branch, uint64_t *out_target_handle);
	int (*capability_branch_commit)(void *context, uint64_t branch);
	int (*capability_branch_rollback)(void *context, uint64_t branch);
	int (*result_slice_create)(void *context, const void *bytes, size_t size,
		uint64_t *out_source_handle);
	int (*result_slice_seal)(void *context, uint64_t source_handle);
	int (*result_slice_install)(void *context, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t *out_target_handle);
	int (*result_slice_install_prepare)(void *context, uint64_t source_handle,
		uint64_t target_install_capability, uint64_t *out_branch,
		uint64_t *out_target_handle);
} registry_v1_worker_backend_t;

typedef struct registry_v1_worker_rescan_result {
	uint64_t client_handle;
	uint64_t snapshot_sequence;
	uint64_t next_cursor;
	uint64_t epoch;
	uint32_t record_count;
	uint32_t wire_size;
} registry_v1_worker_rescan_result_t;

typedef struct registry_v1_worker_rescan_tx {
	registry_v1_rescan_tx_t cursor;
	uint64_t capability_branch;
	registry_v1_status_t cleanup_status;
	bool cursor_committed;
	bool rollback_pending;
	bool active;
} registry_v1_worker_rescan_tx_t;

int registry_v1_worker_drain_watch(registry_v1_t *registry,
	uint64_t watch_identity, const registry_v1_worker_backend_t *backend,
	void *backend_context, uint32_t budget, uint32_t *out_sent);
registry_v1_status_t registry_v1_worker_connect(registry_v1_t *registry,
	registry_v1_connect_tx_t *transaction,
	const registry_v1_worker_backend_t *backend, void *backend_context,
	uint64_t *out_client_handle, uint64_t *out_generation);
registry_v1_status_t registry_v1_worker_rescan(registry_v1_t *registry,
	uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
	uint64_t cursor, uint64_t expected_epoch,
	const registry_v1_worker_backend_t *backend, void *backend_context,
	uint8_t wire_buffer[REGISTRY_V1_RESULT_WIRE_MAX],
	registry_v1_worker_rescan_result_t *out_result);
registry_v1_status_t registry_v1_worker_rescan_prepare(
	registry_v1_t *registry, uint64_t now_ns, uint64_t client_identity,
	uint64_t watch_identity, uint64_t cursor, uint64_t expected_epoch,
	const registry_v1_worker_backend_t *backend, void *backend_context,
	uint8_t wire_buffer[REGISTRY_V1_RESULT_WIRE_MAX],
	registry_v1_worker_rescan_tx_t *transaction,
	registry_v1_worker_rescan_result_t *out_result);
registry_v1_status_t registry_v1_worker_rescan_commit(registry_v1_t *registry,
	const registry_v1_worker_backend_t *backend, void *backend_context,
	registry_v1_worker_rescan_tx_t *transaction);
void registry_v1_worker_rescan_abort(registry_v1_t *registry,
	const registry_v1_worker_backend_t *backend, void *backend_context,
	registry_v1_worker_rescan_tx_t *transaction);

typedef struct supervisor_v1 {
	uint32_t restart_budget;
	uint32_t attempts;
	uint64_t base_backoff_ns;
	uint64_t maximum_backoff_ns;
	uint64_t next_restart_ns;
	bool exhausted;
} supervisor_v1_t;

void supervisor_v1_init(supervisor_v1_t *supervisor, uint32_t restart_budget,
	uint64_t base_backoff_ns, uint64_t maximum_backoff_ns);
bool supervisor_v1_record_failure(supervisor_v1_t *supervisor,
	uint64_t now_ns, uint64_t *out_restart_ns);
void supervisor_v1_record_stable(supervisor_v1_t *supervisor);
