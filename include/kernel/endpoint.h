/*
 * Nonblocking bounded endpoint core.
 *
 * Payload pointers passed here must already refer to stable kernel memory.
 * Syscall user-copy, blocking and waiters belong in adapters layered above
 * this interface.
 */
#pragma once

#include <kernel/kobject.h>
#include <kernel/capability.h>
#include <kernel/call_completion.h>
#include <kernel/resource_account.h>
#include <kernel/wait.h>
#include <utils/list.h>

#define ENDPOINT_MAX_QUEUE_DEPTH 64u
#define ENDPOINT_MAX_INLINE_BYTES 256u
#define ENDPOINT_MAX_ATTACHMENTS CAP_BATCH_MAX_ATTACHMENTS
#define ENDPOINT_MAX_QUEUED_INLINE_BYTES (16u * 1024u)
#define ENDPOINT_MAX_SLICE_BYTES_PER_MESSAGE (4ULL * 1024ULL * 1024ULL)
#define ENDPOINT_MAX_QUEUED_SLICE_BYTES (256ULL * 1024ULL * 1024ULL)
#define ENDPOINT_MAX_WAITERS 64u

#define ENDPOINT_SHUTDOWN_SEND BIT(0)
#define ENDPOINT_SHUTDOWN_RECEIVE BIT(1)

#define ENDPOINT_STATE_SEND_CLOSED BIT(0)
#define ENDPOINT_STATE_RECEIVE_CLOSED BIT(1)
#define ENDPOINT_STATE_DRAIN_PENDING BIT(2)
#define ENDPOINT_STATE_DISCARD_COMPLETED BIT(3)
#define ENDPOINT_STATE_OWNER_DEATH_TRIGGERED BIT(4)

typedef enum {
	ENDPOINT_LIFECYCLE_LIVE = 1,
	ENDPOINT_LIFECYCLE_CLOSING = 2,
	ENDPOINT_LIFECYCLE_DEAD = 3,
} endpoint_lifecycle_t;

typedef struct endpoint endpoint_t;
typedef struct endpoint_message endpoint_message_t;
struct process;
struct wait_operation;
struct wait_operation_participant;
typedef void (*wait_operation_detach_t)(struct wait_operation_participant *);

typedef enum {
	ENDPOINT_WAIT_SEND,
	ENDPOINT_WAIT_RECEIVE,
} endpoint_wait_kind_t;

typedef struct endpoint_send_shape {
	uint32_t inline_length;
	uint32_t attachment_count;
	uint64_t slice_bytes;
} endpoint_send_shape_t;

typedef void (*endpoint_wait_wake_t)(void *context, wait_result_t result);

typedef struct endpoint_waiter {
	list_node_t node;
	endpoint_t *endpoint;
	endpoint_wait_wake_t wake;
	void *wake_context;
	uint32_t inline_length;
	uint32_t attachment_count;
	uint64_t slice_bytes;
	volatile uint32_t readers;
	volatile uint32_t operation_callback_owned;
	endpoint_wait_kind_t kind;
	bool attached;
	struct wait_operation *operation;
	struct wait_operation_participant *operation_participant;
} endpoint_waiter_t;

typedef struct endpoint_limits {
	uint32_t queue_depth;
	uint32_t maximum_inline_bytes;
	uint32_t maximum_attachments;
	uint32_t maximum_queued_inline_bytes;
	uint64_t maximum_queued_slice_bytes;
	uint64_t maximum_slice_bytes_per_message;
} endpoint_limits_t;

typedef struct endpoint_message_header {
	uint64_t transaction_tag;
	uint64_t user_cookie;
	uint32_t opcode;
	uint32_t flags;
} endpoint_message_header_t;

typedef struct endpoint_inspect {
	uint16_t lifecycle;
	uint16_t state_flags;
	uint32_t queue_count;
	uint32_t queue_depth;
	uint64_t queued_inline_bytes;
	uint64_t queued_slice_bytes;
	uint32_t send_waiter_count;
	uint32_t receive_waiter_count;
	uint64_t state_sequence;
} endpoint_inspect_t;

typedef struct endpoint_attachment_result {
	cap_handle_t handle;
	uint64_t rights;
	uint32_t flags;
	uint32_t object_type;
} endpoint_attachment_result_t;

typedef struct endpoint_receive_result {
	endpoint_message_header_t header;
	const void *payload;
	uint32_t payload_length;
	uint32_t attachment_count;
	uint64_t slice_bytes;
	endpoint_attachment_result_t attachments[ENDPOINT_MAX_ATTACHMENTS];
} endpoint_receive_result_t;

/* Caller-owned storage must remain stable until commit or abort. */
typedef struct endpoint_receive_transaction {
	endpoint_t *endpoint;
	endpoint_message_t *message;
	capability_batch_receive_t capability_receive;
	bool active;
} endpoint_receive_transaction_t;

typedef struct endpoint_call_receive_result {
	endpoint_message_header_t header;
	const void *payload;
	uint32_t payload_length;
	cap_handle_t reply_handle;
} endpoint_call_receive_result_t;

/* Caller-owned storage must remain stable until commit or abort. */
typedef struct endpoint_call_receive_transaction {
	endpoint_t *endpoint;
	endpoint_message_t *message;
	capability_publication_transaction_t reply_publication;
	bool active;
} endpoint_call_receive_transaction_t;

/*
 * The account categories are selected by the caller's resource policy.
 * Fixed storage remains charged until physical endpoint release. Queued
 * message storage is charged once to both owner and sender policy accounts.
 */
int endpoint_create(resource_account_t *owner_account,
	size_t fixed_storage_category, size_t queued_message_category,
	const endpoint_limits_t *limits, endpoint_t **out_endpoint);

int endpoint_send(endpoint_t *endpoint, resource_account_t *sender_account,
	size_t sender_message_category, const endpoint_message_header_t *header,
	const void *payload, uint32_t payload_length);

/* transaction must be PREPARED; success transfers it into message escrow. */
int endpoint_send_prepared(endpoint_t *endpoint,
	resource_account_t *sender_account, size_t sender_message_category,
	const endpoint_message_header_t *header, const void *payload,
	uint32_t payload_length, capability_batch_transaction_t *transaction);

/* The queue retains its own completion reference on success. */
int endpoint_call_submit_prepared(endpoint_t *endpoint,
	resource_account_t *sender_account, size_t sender_message_category,
	const endpoint_message_header_t *header, const void *payload,
	uint32_t payload_length, call_completion_t *completion,
	capability_publication_transaction_t *completion_publication);

/*
 * Prepare reserves the FIFO head and invisible target slots. The returned
 * kernel-owned result remains stable outside the queue lock until commit/abort.
 */
int endpoint_receive_prepare(endpoint_t *endpoint,
	capability_table_t *target_table, uint32_t payload_capacity,
	uint32_t attachment_capacity, endpoint_receive_transaction_t *transaction,
	endpoint_receive_result_t *out_result);
int endpoint_receive_commit(endpoint_receive_transaction_t *transaction);
int endpoint_receive_commit_phased(endpoint_receive_transaction_t *transaction,
	capability_batch_publish_t output_publish, void *output_context);
void endpoint_receive_abort(endpoint_receive_transaction_t *transaction);

int endpoint_call_receive_prepare(endpoint_t *endpoint,
	capability_table_t *target_table, uint32_t payload_capacity,
	uint64_t reply_rights, uint32_t reply_flags,
	endpoint_call_receive_transaction_t *transaction,
	endpoint_call_receive_result_t *out_result);
int endpoint_call_receive_commit(
	endpoint_call_receive_transaction_t *transaction);
int endpoint_call_receive_commit_phased(
	endpoint_call_receive_transaction_t *transaction,
	capability_batch_publish_t output_publish, void *output_context);
int endpoint_call_receive_bind_server(
	endpoint_call_receive_transaction_t *transaction, struct process *server);
void endpoint_call_receive_abort(
	endpoint_call_receive_transaction_t *transaction);

/* On -EMSGSIZE, out_payload_length receives the FIFO head's required size. */
int endpoint_receive(endpoint_t *endpoint, void *payload,
	uint32_t payload_capacity, endpoint_message_header_t *out_header,
	uint32_t *out_payload_length);

int endpoint_shutdown(endpoint_t *endpoint, uint32_t flags);
int endpoint_owner_dead(endpoint_t *endpoint);
/* Owner lifetime binding is independent of transferable endpoint capabilities. */
int endpoint_bind_owner(endpoint_t *endpoint, struct process *owner);
void endpoint_unbind_owner(endpoint_t *endpoint);
int endpoint_inspect(endpoint_t *endpoint, endpoint_inspect_t *out_inspect);
void endpoint_waiter_init(endpoint_waiter_t *waiter);
/* Returns 0 when attached, 1 when the condition should be retried, or errno. */
int endpoint_waiter_attach(endpoint_t *endpoint, endpoint_waiter_t *waiter,
	endpoint_wait_kind_t kind, uint32_t inline_length, uint64_t slice_bytes,
	endpoint_wait_wake_t wake, void *wake_context);
void endpoint_waiter_detach(endpoint_waiter_t *waiter);
int endpoint_waiter_attach_operation(endpoint_t *endpoint,
	endpoint_waiter_t *waiter, endpoint_wait_kind_t kind,
	const endpoint_send_shape_t *shape, struct wait_operation *operation,
	struct wait_operation_participant *participant,
	wait_operation_detach_t detach, bool terminal_ready);
/* Returns true once no source callback can still settle the participant. */
bool endpoint_waiter_try_detach_operation(endpoint_waiter_t *waiter);
int endpoint_send_shape_validate(endpoint_t *endpoint,
	const endpoint_send_shape_t *shape);
bool endpoint_wait_is_ready(endpoint_t *endpoint, endpoint_wait_kind_t kind,
	const endpoint_send_shape_t *shape, bool terminal_ready);

kobject_t *endpoint_kobject(endpoint_t *endpoint);
endpoint_t *endpoint_from_kobject(kobject_t *object);
bool endpoint_try_get(endpoint_t *endpoint);
void endpoint_put(endpoint_t *endpoint);

#ifdef ZERO_HOST_TEST
typedef struct endpoint_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
	void (*lock)(void);
	void (*unlock)(void);
} endpoint_test_backend_t;
void endpoint_set_test_backend(const endpoint_test_backend_t *backend);
#endif
