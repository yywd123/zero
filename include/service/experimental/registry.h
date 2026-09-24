#pragma once

#include <service/experimental/registry_api.h>
#include <service/experimental/registry_protocol.h>
#include <service/experimental/contract_identity.h>
#include <zero/experimental/registry_wire.h>

#define REGISTRY_MAX_ENROLLMENTS 16U
#define REGISTRY_MAX_PUBLICATIONS 16U
#define REGISTRY_MAX_WATCHES 8U
#define REGISTRY_WATCH_QUEUE_DEPTH 16U
#define REGISTRY_MAX_CURSORS 4U
#define REGISTRY_RESCAN_PAGE 8U

#define REGISTRY_NAME_MAX ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_NAME_MAX
#define REGISTRY_PROPERTY_MAX ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_MAX
#define REGISTRY_PROPERTY_KEY_MAX \
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_KEY_MAX
#define REGISTRY_PROPERTY_VALUE_MAX \
	ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_PROPERTY_VALUE_MAX

typedef struct registry_key {
	uint8_t name_length;
	uint8_t interface_id[16];
	char name[REGISTRY_NAME_MAX];
} registry_key_t;

typedef struct registry_property {
	uint8_t key_length;
	uint8_t value_length;
	uint8_t key[REGISTRY_PROPERTY_KEY_MAX];
	uint8_t value[REGISTRY_PROPERTY_VALUE_MAX];
} registry_property_t;

typedef uint32_t registry_status_t;

#define REGISTRY_OK 0U
#define REGISTRY_INVALID_ARGUMENT 1U
#define REGISTRY_NOT_AUTHORIZED 2U
#define REGISTRY_NOT_FOUND 3U
#define REGISTRY_ALREADY_EXISTS 4U
#define REGISTRY_NOT_SUPPORTED 5U
#define REGISTRY_RESOURCE_EXHAUSTED 6U
#define REGISTRY_STALE_GENERATION 7U
#define REGISTRY_PROVIDER_DEAD 8U
#define REGISTRY_OVERFLOW_REQUIRED 9U
#define REGISTRY_INTERNAL_ERROR 10U

typedef struct registry_enrollment {
	zero_experimental_contract_identity_t contract_identity;
	uint64_t identity;
	uint64_t install_capability;
	uint64_t control_endpoint;
	uint32_t policy_class;
	bool provider;
	bool occupied;
} registry_enrollment_t;

typedef enum registry_publication_state {
	REGISTRY_PUBLICATION_FREE = 0,
	REGISTRY_PUBLICATION_PREPARED = 1,
	REGISTRY_PUBLICATION_LIVE = 2,
	REGISTRY_PUBLICATION_REMOVING = 3,
} registry_publication_state_t;

typedef struct registry_publication {
	zero_experimental_contract_identity_t contract_identity;
	registry_key_t key;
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
	registry_property_t properties[REGISTRY_PROPERTY_MAX];
	registry_publication_state_t state;
} registry_publication_t;

typedef struct registry_publication_cleanup {
	uint64_t listener_source_handle;
	uint64_t lease_source_handle;
} registry_publication_cleanup_t;

typedef struct registry_unenroll_result {
	uint64_t install_capability_handle;
	uint64_t control_endpoint_handle;
	registry_publication_cleanup_t publications[REGISTRY_MAX_PUBLICATIONS];
	uint64_t watch_send_handles[REGISTRY_MAX_WATCHES];
	uint8_t publication_count;
	uint8_t watch_count;
} registry_unenroll_result_t;

typedef struct registry_publish_tx {
	zero_experimental_contract_identity_t contract_identity;
	uint16_t slot;
	uint64_t provider_identity;
	uint64_t generation;
	uint64_t incarnation;
	bool active;
} registry_publish_tx_t;

typedef struct registry_unpublish_tx {
	uint16_t slot;
	uint16_t reason;
	uint64_t provider_identity;
	uint64_t generation;
	uint64_t publication_incarnation;
	bool active;
} registry_unpublish_tx_t;

typedef struct registry_connect_tx {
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
	registry_status_t cleanup_status;
	bool cleanup_rollback;
	bool cleanup_pending;
	bool active;
} registry_connect_tx_t;

typedef struct registry_watch_create_tx {
	registry_key_t filter;
	uint16_t slot;
	uint64_t client_identity;
	uint64_t event_endpoint;
	uint64_t identity;
	uint64_t previous_next_watch_identity;
	bool interface_present;
	bool include_existing;
	bool active;
} registry_watch_create_tx_t;

typedef enum registry_event_type {
	REGISTRY_EVENT_ADDED = 1,
	REGISTRY_EVENT_REMOVED = 2,
	REGISTRY_EVENT_OVERFLOW = 3,
} registry_event_type_t;

typedef struct registry_event {
	registry_key_t key;
	uint64_t generation;
	uint64_t sequence;
	uint16_t type;
	uint16_t remove_reason;
	uint16_t major;
	uint16_t minor;
} registry_event_t;

typedef struct registry_watch {
	uint64_t identity;
	uint64_t client_identity;
	uint64_t event_endpoint;
	registry_key_t filter;
	registry_event_t queue[REGISTRY_WATCH_QUEUE_DEPTH];
	uint8_t head;
	uint8_t count;
	bool interface_present;
	bool overflow_pending;
	uint64_t overflow_from_sequence;
	bool transport_overflow_pending;
	uint64_t transport_overflow_sequence;
	bool occupied;
} registry_watch_t;

typedef struct registry_snapshot_record {
	registry_key_t key;
	uint64_t generation;
	uint64_t provider_nonce;
	uint64_t sequence;
	uint64_t epoch;
	uint16_t major;
	uint16_t minor;
	uint8_t property_count;
	registry_property_t properties[REGISTRY_PROPERTY_MAX];
} registry_snapshot_record_t;

typedef struct registry_cursor {
	uint64_t identity;
	uint64_t watch_identity;
	uint64_t snapshot_sequence;
	uint64_t expiry_ns;
	uint64_t incarnation;
	uint8_t count;
	uint8_t next;
	registry_snapshot_record_t records[REGISTRY_MAX_PUBLICATIONS];
	bool occupied;
} registry_cursor_t;

typedef struct registry_rescan_tx {
	registry_cursor_t staged_cursor;
	uint16_t cursor_slot;
	uint8_t start;
	uint8_t end;
	uint64_t cursor_incarnation;
	uint64_t previous_next_cursor_identity;
	uint64_t previous_next_incarnation;
	bool new_cursor;
	bool active;
} registry_rescan_tx_t;

typedef void (*registry_owner_assert_fn)(void *context);

typedef struct registry {
	registry_enrollment_t enrollments[REGISTRY_MAX_ENROLLMENTS];
	registry_publication_t publications[REGISTRY_MAX_PUBLICATIONS];
	registry_watch_t watches[REGISTRY_MAX_WATCHES];
	registry_cursor_t cursors[REGISTRY_MAX_CURSORS];
	uint64_t connect_incarnations[REGISTRY_MAX_PUBLICATIONS];
	uint64_t generation_floor[REGISTRY_MAX_PUBLICATIONS];
	registry_key_t generation_keys[REGISTRY_MAX_PUBLICATIONS];
	bool generation_key_used[REGISTRY_MAX_PUBLICATIONS];
	uint64_t epoch;
	uint64_t sequence;
	uint64_t next_watch_identity;
	uint64_t next_cursor_identity;
	uint64_t next_incarnation;
	registry_owner_assert_fn owner_assert;
	void *owner_assert_context;
	bool failed;
} registry_t;

typedef struct registry_rescan_page {
	registry_snapshot_record_t records[REGISTRY_RESCAN_PAGE];
	uint32_t count;
	uint64_t snapshot_sequence;
	uint64_t next_cursor;
	uint64_t epoch;
} registry_rescan_page_t;

void registry_init(registry_t *registry, uint64_t epoch);
void registry_set_owner_assert(registry_t *registry,
	registry_owner_assert_fn owner_assert, void *context);
#ifdef ZERO_HOST_TEST
/* 仅host测试使用的无contract入口。生产路径只能经registry_enroll_with_contract登记有效identity，
 * 因此该入口不参与生产artifact；保留它是为了让测试不必构造contract identity，而不是为了兼容旧API。 */
registry_status_t registry_enroll(registry_t *registry,
	uint64_t identity, uint64_t install_capability, uint64_t control_endpoint,
	uint32_t policy_class, bool provider);
#endif
registry_status_t registry_enroll_with_contract(registry_t *registry,
	const zero_experimental_contract_identity_t *contract_identity,
	uint64_t identity, uint64_t install_capability, uint64_t control_endpoint,
	uint32_t policy_class, bool provider);
registry_status_t registry_unenroll(registry_t *registry,
	uint64_t identity, uint16_t publication_reason,
	registry_unenroll_result_t *out_result);
registry_status_t registry_publish_prepare(registry_t *registry,
	uint64_t provider_identity, const registry_key_t *key, uint16_t major,
	uint16_t minor, uint64_t provider_nonce, uint64_t expected_generation,
	registry_publish_tx_t *transaction);
registry_status_t registry_publish_prepare_properties(
	registry_t *registry, uint64_t provider_identity,
	const registry_key_t *key, uint16_t major, uint16_t minor,
	const registry_property_t *properties, uint8_t property_count,
	uint64_t provider_nonce, uint64_t expected_generation,
	registry_publish_tx_t *transaction);
registry_status_t registry_publish_commit(registry_t *registry,
	registry_publish_tx_t *transaction, uint64_t listener, uint64_t lease,
	uint64_t *out_generation);
void registry_publish_abort(registry_t *registry,
	registry_publish_tx_t *transaction);
registry_status_t registry_unpublish(registry_t *registry,
	uint64_t provider_identity, const registry_key_t *key,
	uint64_t generation, uint16_t reason);
registry_status_t registry_unpublish_collect(registry_t *registry,
	uint64_t provider_identity, const registry_key_t *key,
	uint64_t generation, uint16_t reason,
	registry_publication_cleanup_t *out_cleanup);
registry_status_t registry_unpublish_prepare(registry_t *registry,
	uint64_t provider_identity, const registry_key_t *key,
	uint64_t generation, uint16_t reason,
	registry_unpublish_tx_t *transaction,
	registry_publication_cleanup_t *out_cleanup);
registry_status_t registry_unpublish_commit(registry_t *registry,
	registry_unpublish_tx_t *transaction);
void registry_unpublish_abort(registry_t *registry,
	registry_unpublish_tx_t *transaction);
void registry_provider_dead(registry_t *registry,
	uint64_t provider_identity, uint16_t reason);
registry_status_t registry_provider_dead_collect(registry_t *registry,
	uint64_t provider_identity, uint16_t reason,
	registry_publication_cleanup_t out_cleanup[REGISTRY_MAX_PUBLICATIONS],
	uint8_t *out_count);
registry_status_t registry_connect_prepare(registry_t *registry,
	uint64_t client_identity, const registry_key_t *key, uint16_t major,
	uint16_t minimum_minor, uint64_t minimum_generation,
	registry_connect_tx_t *transaction);
registry_status_t registry_connect_prepare_properties(
	registry_t *registry, uint64_t client_identity,
	const registry_key_t *key, uint16_t major, uint16_t minimum_minor,
	const registry_property_t *properties, uint8_t property_count,
	uint64_t minimum_generation, registry_connect_tx_t *transaction);
registry_status_t registry_connect_commit(registry_t *registry,
	registry_connect_tx_t *transaction, uint64_t installed_handle,
	uint64_t *out_handle, uint64_t *out_generation);
void registry_connect_abort(registry_t *registry,
	registry_connect_tx_t *transaction);
registry_status_t registry_watch_create(registry_t *registry,
	uint64_t client_identity, const registry_key_t *filter,
	bool interface_present, uint64_t event_endpoint, bool include_existing,
	uint64_t *out_watch_identity);
registry_status_t registry_watch_create_prepare(registry_t *registry,
	uint64_t client_identity, const registry_key_t *filter,
	bool interface_present, uint64_t event_endpoint, bool include_existing,
	registry_watch_create_tx_t *transaction,
	uint64_t *out_watch_identity);
registry_status_t registry_watch_create_commit(registry_t *registry,
	registry_watch_create_tx_t *transaction);
void registry_watch_create_abort(registry_t *registry,
	registry_watch_create_tx_t *transaction);
registry_status_t registry_watch_pop(registry_t *registry,
	uint64_t client_identity, uint64_t watch_identity,
	registry_event_t *out_event);
registry_status_t registry_rescan_prepare(registry_t *registry,
	uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
	uint64_t cursor, uint64_t expected_epoch, registry_rescan_tx_t *transaction,
	registry_rescan_page_t *out_page);
registry_status_t registry_rescan_commit(registry_t *registry,
	registry_rescan_tx_t *transaction);
void registry_rescan_abort(registry_t *registry,
	registry_rescan_tx_t *transaction);
registry_status_t registry_rescan(registry_t *registry,
	uint64_t now_ns, uint64_t client_identity, uint64_t watch_identity,
	uint64_t cursor, uint64_t expected_epoch, registry_rescan_page_t *out_page);

typedef struct registry_dispatch_completion {
	uint64_t publication_listener_source_handle;
	uint64_t publication_lease_source_handle;
	uint64_t provider_listener_reply_handle;
	uint64_t provider_lease_reply_handle;
	uint64_t watch_send_handle;
	uint64_t client_watch_receive_handle;
	uint64_t client_endpoint_reply_handle;
	uint64_t installed_client_branch;
	uint64_t result_slice_reply_handle;
	uint64_t result_slice_branch;
	uint64_t now_ns;
	bool result_slice_delivered;
} registry_dispatch_completion_t;

typedef struct registry_dispatch_output {
	uint8_t inline_bytes[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_INLINE_MAX];
	uint32_t inline_size;
	zero_experimental_registry_wire_v1_status_t status;
	uint16_t opcode;
	bool close_descriptor;
	bool rollback_required;
	uint64_t rollback_handle;
	uint64_t rollback_branch;
	registry_publication_cleanup_t publication_cleanup;
	registry_rescan_tx_t rescan_transaction;
	bool rescan_commit_required;
	uint64_t actual_endpoint_rights;
	uint32_t actual_capability_flags;
	uint16_t actual_major;
	uint16_t actual_minor;
} registry_dispatch_output_t;

typedef enum registry_dispatch_disposition {
	REGISTRY_DISPATCH_NONE = 0,
	REGISTRY_DISPATCH_COMMIT_AFTER_REPLY = 1,
	REGISTRY_DISPATCH_ROLLBACK = 2,
} registry_dispatch_disposition_t;

typedef struct registry_dispatch_tx {
	registry_publish_tx_t publish;
	registry_unpublish_tx_t unpublish;
	registry_connect_tx_t connect;
	registry_watch_create_tx_t watch;
	registry_rescan_tx_t rescan;
	uint64_t listener;
	uint64_t lease;
	uint64_t installed_client_handle;
	uint64_t previous_next_incarnation;
	uint16_t opcode;
	registry_dispatch_disposition_t disposition;
	bool active;
} registry_dispatch_tx_t;
