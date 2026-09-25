#include <kernel/endpoint.h>
#include <kernel/clocksource.h>
#include <kernel/lifetime_anchor.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>

#include <mm/kmalloc.h>
#include <mm/memory_slice.h>

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/lock.h>
#include <utils/memutils.h>

typedef enum endpoint_message_kind {
	ENDPOINT_MESSAGE_DATAGRAM = 0,
	ENDPOINT_MESSAGE_CALL = 1,
} endpoint_message_kind_t;

struct endpoint_message {
	struct endpoint_message *discard_next;
	resource_account_t *owner_account;
	resource_account_t *sender_account;
	size_t owner_category;
	size_t sender_category;
	uint64_t charge;
	endpoint_message_header_t header;
	uint32_t payload_length;
	uint32_t attachment_count;
	uint64_t slice_bytes;
	volatile uint32_t references;
	bool receive_reserved;
	endpoint_message_kind_t kind;
	call_completion_t *completion;
	endpoint_call_receive_transaction_t *active_call_receive;
	cap_escrow_t *escrow;
	uint8_t payload[];
};

struct endpoint {
	kobject_t object;
	ranked_spinlock_t lock;
	resource_account_t *owner_account;
	size_t fixed_storage_category;
	size_t queued_message_category;
	uint64_t fixed_storage_charge;
	endpoint_message_t **ring;
	uint32_t queue_depth;
	uint32_t maximum_inline_bytes;
	uint32_t maximum_attachments;
	uint32_t maximum_queued_inline_bytes;
	uint64_t maximum_queued_slice_bytes;
	uint64_t maximum_slice_bytes_per_message;
	uint32_t head;
	uint32_t tail;
	uint32_t count;
	uint64_t queued_inline_bytes;
	uint64_t queued_slice_bytes;
	uint64_t state_sequence;
	uint16_t state_flags;
	lifetime_subscription_t owner_subscription;
	list_node_t send_waiters;
	list_node_t receive_waiters;
	uint32_t send_waiter_count;
	uint32_t receive_waiter_count;
};

typedef struct endpoint_wake_batch {
	endpoint_waiter_t *waiters[ENDPOINT_MAX_WAITERS];
	uint32_t count;
	wait_result_t result;
} endpoint_wake_batch_t;

#ifdef ZERO_HOST_TEST
static endpoint_test_backend_t test_backend;

void endpoint_set_test_backend(const endpoint_test_backend_t *backend) {
	test_backend = backend ? *backend : (endpoint_test_backend_t){0};
}
#endif

static void *endpoint_allocate(size_t size) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free)
		return test_backend.allocate(size);
#endif
	return kmalloc(size, 0);
}

static void endpoint_free(void *allocation) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free) {
		test_backend.free(allocation);
		return;
	}
#endif
	kfree(allocation);
}

static void endpoint_object_put(endpoint_t *endpoint) {
	kobject_put(&endpoint->object);
}

static irq_flags_t endpoint_lock(endpoint_t *endpoint) {
#ifdef ZERO_HOST_TEST
	if(test_backend.lock && test_backend.unlock) {
		test_backend.lock();
		return 0;
	}
#endif
	return ranked_spinlock_acquire(&endpoint->lock);
}

static void endpoint_unlock(endpoint_t *endpoint, irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	if(test_backend.lock && test_backend.unlock) {
		test_backend.unlock();
		return;
	}
#endif
	ranked_spinlock_release(&endpoint->lock, flags);
}

static bool endpoint_send_admissible_locked(endpoint_t *endpoint,
		uint32_t inline_length, uint64_t slice_bytes) {
	return endpoint->count < endpoint->queue_depth
		&& inline_length <= endpoint->maximum_queued_inline_bytes
			- endpoint->queued_inline_bytes
		&& slice_bytes <= endpoint->maximum_queued_slice_bytes
			- endpoint->queued_slice_bytes;
}

static int endpoint_send_shape_validate_locked(endpoint_t *endpoint,
		const endpoint_send_shape_t *shape) {
	if(!shape || shape->inline_length > endpoint->maximum_inline_bytes
			|| shape->attachment_count > endpoint->maximum_attachments
			|| shape->slice_bytes > endpoint->maximum_slice_bytes_per_message
			|| (shape->attachment_count == 0 && shape->slice_bytes != 0))
		return -EINVAL;
	return 0;
}

static void endpoint_collect_waiter_locked(endpoint_t *endpoint,
		endpoint_waiter_t *waiter, endpoint_wake_batch_t *batch) {
	list_remove(&waiter->node);
	list_init(&waiter->node);
	waiter->attached = false;
	waiter->endpoint = NULL;
	if(waiter->operation) {
		if(!wait_operation_get(waiter->operation))
			panic("endpoint: failed to retain waiter callback operation");
		atomic_store(&waiter->operation_callback_owned, 1, ATOMIC_RELEASE);
	} else {
		atomic_add_fetch(&waiter->readers, 1, ATOMIC_RELAXED);
	}
	if(waiter->kind == ENDPOINT_WAIT_SEND) endpoint->send_waiter_count--;
	else endpoint->receive_waiter_count--;
	batch->waiters[batch->count++] = waiter;
}

static void endpoint_wake_batch_run(endpoint_wake_batch_t *batch) {
	for(uint32_t i = 0; i < batch->count; i++) {
		endpoint_waiter_t *waiter = batch->waiters[i];
		if(waiter->operation) {
			wait_operation_t *operation = waiter->operation;
			wait_operation_participant_t *participant
				= waiter->operation_participant;
			(void)wait_operation_complete(operation, batch->result, 0);
			(void)sched_wait_operation_wake(operation);
			waiter->operation = NULL;
			waiter->operation_participant = NULL;
			atomic_store(&waiter->operation_callback_owned, 0, ATOMIC_RELEASE);
			if(participant)
				(void)wait_operation_participant_settle(participant);
			wait_operation_put(operation);
		} else {
			waiter->wake(waiter->wake_context, batch->result);
			atomic_sub_fetch(&waiter->readers, 1, ATOMIC_RELEASE);
		}
	}
}

static void endpoint_collect_receive_locked(endpoint_t *endpoint,
		endpoint_wake_batch_t *batch) {
	if(list_empty(&endpoint->receive_waiters)) return;
	endpoint_waiter_t *waiter = container_of(endpoint->receive_waiters.next,
		endpoint_waiter_t, node);
	endpoint_collect_waiter_locked(endpoint, waiter, batch);
}

static void endpoint_collect_send_locked(endpoint_t *endpoint,
		endpoint_wake_batch_t *batch) {
	list_node_t *node = endpoint->send_waiters.next;
	while(node != &endpoint->send_waiters) {
		endpoint_waiter_t *waiter = container_of(node, endpoint_waiter_t, node);
		node = node->next;
		if(!endpoint_send_admissible_locked(endpoint, waiter->inline_length,
				waiter->slice_bytes))
			continue;
		endpoint_collect_waiter_locked(endpoint, waiter, batch);
	}
}

static void endpoint_collect_all_locked(endpoint_t *endpoint,
		list_node_t *list, endpoint_wake_batch_t *batch) {
	while(!list_empty(list)) {
		endpoint_waiter_t *waiter = container_of(list->next,
			endpoint_waiter_t, node);
		endpoint_collect_waiter_locked(endpoint, waiter, batch);
	}
}

static void endpoint_account_debit(resource_account_t *account,
		size_t category, uint64_t amount) {
	if(resource_account_debit(account, category, amount) != 0)
		panic("endpoint: resource account debit mismatch");
}

static void endpoint_message_destroy(endpoint_message_t *message) {
	if(message->escrow) {
		cap_escrow_cleanup_t cleanup = {0};
		cap_escrow_discard(message->escrow, &cleanup);
		cap_escrow_cleanup_finish(&cleanup);
		cap_escrow_put(message->escrow);
	}
	if(message->completion) call_completion_put(message->completion);
	endpoint_account_debit(message->owner_account, message->owner_category,
		message->charge);
	endpoint_account_debit(message->sender_account, message->sender_category,
		message->charge);
	resource_account_release(message->owner_account);
	resource_account_release(message->sender_account);
	endpoint_free(message);
}

static void endpoint_message_get(endpoint_message_t *message) {
	atomic_fetch_add(&message->references, 1, ATOMIC_RELAXED);
}

static void endpoint_message_put(endpoint_message_t *message) {
	if(atomic_sub_fetch(&message->references, 1, ATOMIC_ACQ_REL) == 0)
		endpoint_message_destroy(message);
}

static void endpoint_message_list_release(endpoint_message_t *messages) {
	while(messages) {
		endpoint_message_t *next = messages->discard_next;
		if(messages->kind == ENDPOINT_MESSAGE_CALL)
			(void)call_completion_server_dead(messages->completion);
		else if(messages->escrow) {
			cap_escrow_cleanup_t cleanup = {0};
			cap_escrow_discard(messages->escrow, &cleanup);
			cap_escrow_cleanup_finish(&cleanup);
		}
		endpoint_message_put(messages);
		messages = next;
	}
}

static endpoint_message_t *endpoint_detach_messages_locked(
		endpoint_t *endpoint) {
	endpoint_message_t *messages = NULL;
	endpoint_message_t **tail = &messages;
	while(endpoint->count != 0) {
		endpoint_message_t *message = endpoint->ring[endpoint->head];
		if(message->kind == ENDPOINT_MESSAGE_CALL
				&& message->active_call_receive)
			capability_publication_abort(
				&message->active_call_receive->reply_publication, -EOBJCLOSED);
		endpoint->ring[endpoint->head] = NULL;
		endpoint->head = (endpoint->head + 1) % endpoint->queue_depth;
		endpoint->count--;
		message->discard_next = NULL;
		*tail = message;
		tail = &message->discard_next;
	}
	endpoint->tail = endpoint->head;
	endpoint->queued_inline_bytes = 0;
	endpoint->queued_slice_bytes = 0;
	return messages;
}

static void endpoint_release(kobject_t *base) {
	endpoint_t *endpoint = container_of(base, endpoint_t, object);
	lifetime_subscription_unbind(&endpoint->owner_subscription);
	endpoint_message_t *messages = endpoint_detach_messages_locked(endpoint);
	endpoint_message_list_release(messages);
	endpoint_account_debit(endpoint->owner_account,
		endpoint->fixed_storage_category, endpoint->fixed_storage_charge);
	resource_account_release(endpoint->owner_account);
	endpoint_free(endpoint->ring);
	endpoint_free(endpoint);
}

static int endpoint_limits_validate(const endpoint_limits_t *limits) {
	if(!limits || limits->queue_depth == 0) return -EINVAL;
	if(limits->queue_depth > ENDPOINT_MAX_QUEUE_DEPTH
			|| limits->maximum_inline_bytes > ENDPOINT_MAX_INLINE_BYTES
			|| limits->maximum_attachments > ENDPOINT_MAX_ATTACHMENTS
			|| limits->maximum_queued_inline_bytes
				> ENDPOINT_MAX_QUEUED_INLINE_BYTES
			|| limits->maximum_slice_bytes_per_message
				> ENDPOINT_MAX_SLICE_BYTES_PER_MESSAGE
			|| limits->maximum_queued_slice_bytes
				> ENDPOINT_MAX_QUEUED_SLICE_BYTES)
		return -ERANGE;
	if(limits->maximum_inline_bytes != 0
			&& limits->maximum_queued_inline_bytes
				< limits->maximum_inline_bytes)
		return -EINVAL;
	if(limits->maximum_attachments == 0) {
		if(limits->maximum_slice_bytes_per_message != 0
				|| limits->maximum_queued_slice_bytes != 0)
			return -EINVAL;
	} else if(limits->maximum_slice_bytes_per_message == 0
			|| limits->maximum_queued_slice_bytes
				< limits->maximum_slice_bytes_per_message) {
		return -EINVAL;
	}
	return 0;
}

int endpoint_create(resource_account_t *owner_account,
		size_t fixed_storage_category, size_t queued_message_category,
		const endpoint_limits_t *limits, endpoint_t **out_endpoint) {
	if(!out_endpoint) return -EINVAL;
	*out_endpoint = NULL;
	if(!owner_account) return -EINVAL;
	int ret = endpoint_limits_validate(limits);
	if(ret != 0) return ret;
	uint64_t queued_quota;
	ret = resource_account_read(owner_account, queued_message_category, NULL,
		&queued_quota);
	if(ret != 0) return ret;

	size_t ring_size = limits->queue_depth * sizeof(endpoint_message_t *);
	uint64_t fixed_charge = sizeof(endpoint_t) + ring_size;
	if(!resource_account_try_get(owner_account)) return -EOBJCLOSED;
	ret = resource_account_charge(owner_account, fixed_storage_category,
		fixed_charge);
	if(ret != 0) {
		resource_account_release(owner_account);
		return ret;
	}

	endpoint_t *endpoint = endpoint_allocate(sizeof(*endpoint));
	endpoint_message_t **ring = endpoint_allocate(ring_size);
	if(!endpoint || !ring) {
		endpoint_free(ring);
		endpoint_free(endpoint);
		endpoint_account_debit(owner_account, fixed_storage_category,
			fixed_charge);
		resource_account_release(owner_account);
		return -ENOMEM;
	}

	memset(endpoint, 0, sizeof(*endpoint));
	memset(ring, 0, ring_size);
	kobject_init(&endpoint->object, KOBJECT_TYPE_ENDPOINT, endpoint_release);
	ranked_spinlock_init(&endpoint->lock, LOCK_RANK_WAIT_QUEUE, "endpoint");
	endpoint->owner_account = owner_account;
	endpoint->fixed_storage_category = fixed_storage_category;
	endpoint->queued_message_category = queued_message_category;
	endpoint->fixed_storage_charge = fixed_charge;
	endpoint->ring = ring;
	endpoint->queue_depth = limits->queue_depth;
	endpoint->maximum_inline_bytes = limits->maximum_inline_bytes;
	endpoint->maximum_attachments = limits->maximum_attachments;
	endpoint->maximum_queued_inline_bytes
		= limits->maximum_queued_inline_bytes;
	endpoint->maximum_queued_slice_bytes
		= limits->maximum_queued_slice_bytes;
	endpoint->maximum_slice_bytes_per_message
		= limits->maximum_slice_bytes_per_message;
	endpoint->state_sequence = 1;
	lifetime_subscription_init(&endpoint->owner_subscription);
	list_init(&endpoint->send_waiters);
	list_init(&endpoint->receive_waiters);
	*out_endpoint = endpoint;
	return 0;
}

typedef struct endpoint_send_publish {
	endpoint_t *endpoint;
	endpoint_message_t *message;
	cap_escrow_t **escrow_owner;
} endpoint_send_publish_t;

static void endpoint_send_publish(void *context) {
	endpoint_send_publish_t *publish = context;
	endpoint_t *endpoint = publish->endpoint;
	endpoint_message_t *message = publish->message;
	endpoint->ring[endpoint->tail] = message;
	endpoint->tail = (endpoint->tail + 1) % endpoint->queue_depth;
	endpoint->count++;
	endpoint->queued_inline_bytes += message->payload_length;
	endpoint->queued_slice_bytes += message->slice_bytes;
	endpoint->state_sequence++;
	if(publish->escrow_owner) {
		message->escrow = *publish->escrow_owner;
		*publish->escrow_owner = NULL;
	}
}

static int endpoint_escrow_slice_bytes(cap_escrow_t *escrow,
		uint64_t *out_bytes) {
	if(!escrow) return -EINVAL;
	uint32_t count = cap_escrow_count(escrow);
	if(count == 0 || count > ENDPOINT_MAX_ATTACHMENTS)
		return -EINVAL;
	uint64_t bytes = 0;
	for(uint32_t i = 0; i < count; i++) {
		uint64_t length;
		int ret = cap_escrow_memory_slice_length(escrow, i, &length);
		if(ret != 0) return ret;
		if(length > UINT64_MAX - bytes) return -EOVERFLOW;
		bytes += length;
	}
	*out_bytes = bytes;
	return 0;
}

static int endpoint_send_internal(endpoint_t *endpoint,
		resource_account_t *sender_account,
		size_t sender_message_category, const endpoint_message_header_t *header,
		const void *payload, uint32_t payload_length,
		cap_escrow_t **escrow_owner) {
	if(!endpoint || !sender_account || !header
			|| (payload_length != 0 && !payload))
		return -EINVAL;
	if(header->flags != 0) return -EINVAL;
	if(!kobject_try_get(&endpoint->object)) return -EOBJCLOSED;
	if(payload_length > endpoint->maximum_inline_bytes) {
		endpoint_object_put(endpoint);
		return -EMSGSIZE;
	}
	uint32_t attachment_count = 0;
	uint64_t slice_bytes = 0;
	if(escrow_owner && *escrow_owner) {
		int ret = endpoint_escrow_slice_bytes(*escrow_owner, &slice_bytes);
		if(ret != 0) {
			endpoint_object_put(endpoint);
			return ret;
		}
		attachment_count = cap_escrow_count(*escrow_owner);
		if(attachment_count > endpoint->maximum_attachments
				|| slice_bytes > endpoint->maximum_slice_bytes_per_message) {
			endpoint_object_put(endpoint);
			return -EMSGSIZE;
		}
	}

	uint64_t charge = sizeof(endpoint_message_t) + payload_length;
	endpoint_message_t *message = endpoint_allocate((size_t)charge);
	if(!message) {
		endpoint_object_put(endpoint);
		return -ENOMEM;
	}
	if(!resource_account_try_get(endpoint->owner_account)) {
		endpoint_free(message);
		endpoint_object_put(endpoint);
		return -EOBJCLOSED;
	}
	if(!resource_account_try_get(sender_account)) {
		resource_account_release(endpoint->owner_account);
		endpoint_free(message);
		endpoint_object_put(endpoint);
		return -EOBJCLOSED;
	}

	int ret = resource_account_charge(endpoint->owner_account,
		endpoint->queued_message_category, charge);
	if(ret == 0) {
		ret = resource_account_charge(sender_account, sender_message_category,
			charge);
		if(ret != 0)
			endpoint_account_debit(endpoint->owner_account,
				endpoint->queued_message_category, charge);
	}
	if(ret != 0) {
		resource_account_release(sender_account);
		resource_account_release(endpoint->owner_account);
		endpoint_free(message);
		endpoint_object_put(endpoint);
		return ret;
	}

	message->discard_next = NULL;
	message->owner_account = endpoint->owner_account;
	message->sender_account = sender_account;
	message->owner_category = endpoint->queued_message_category;
	message->sender_category = sender_message_category;
	message->charge = charge;
	message->header = *header;
	message->payload_length = payload_length;
	message->attachment_count = attachment_count;
	message->slice_bytes = slice_bytes;
	message->references = 1;
	message->receive_reserved = false;
	message->kind = ENDPOINT_MESSAGE_DATAGRAM;
	message->completion = NULL;
	message->active_call_receive = NULL;
	message->escrow = NULL;
	if(payload_length != 0)
		memcpy(message->payload, payload, payload_length);
	endpoint_wake_batch_t wakes = {.result = WAIT_RESULT_CONDITION};
	cap_escrow_cleanup_t send_cleanup = {0};
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->state_flags
			& (ENDPOINT_STATE_SEND_CLOSED | ENDPOINT_STATE_RECEIVE_CLOSED))
		ret = -EOBJCLOSED;
	else if(endpoint->count == endpoint->queue_depth
			|| payload_length > endpoint->maximum_queued_inline_bytes
				- endpoint->queued_inline_bytes
			|| slice_bytes > endpoint->maximum_queued_slice_bytes
				- endpoint->queued_slice_bytes)
		ret = -EAGAIN;
	else {
		if(escrow_owner && *escrow_owner) {
			endpoint_send_publish_t publish = {
				.endpoint = endpoint,
				.message = message,
				.escrow_owner = escrow_owner,
			};
			ret = cap_escrow_publish(*escrow_owner, endpoint_send_publish,
				&publish, &send_cleanup);
		} else {
			endpoint_send_publish(&(endpoint_send_publish_t) {
				.endpoint = endpoint,
				.message = message,
			});
			ret = 0;
		}
		if(ret == 0) message = NULL;
		if(ret == 0) endpoint_collect_receive_locked(endpoint, &wakes);
	}
	endpoint_unlock(endpoint, flags);
	cap_escrow_cleanup_finish(&send_cleanup);
	endpoint_wake_batch_run(&wakes);

	if(message) endpoint_message_put(message);
	endpoint_object_put(endpoint);
	return ret;
}

int endpoint_send(endpoint_t *endpoint, resource_account_t *sender_account,
		size_t sender_message_category, const endpoint_message_header_t *header,
		const void *payload, uint32_t payload_length) {
	return endpoint_send_internal(endpoint, sender_account,
		sender_message_category, header, payload, payload_length, NULL);
}

int endpoint_send_prepared(endpoint_t *endpoint,
		resource_account_t *sender_account, size_t sender_message_category,
		const endpoint_message_header_t *header, const void *payload,
		uint32_t payload_length, cap_escrow_t **escrow) {
	if(!escrow || !*escrow) return -EINVAL;
	return endpoint_send_internal(endpoint, sender_account,
		sender_message_category, header, payload, payload_length, escrow);
}

int endpoint_call_submit_prepared(endpoint_t *endpoint,
		resource_account_t *sender_account, size_t sender_message_category,
		const endpoint_message_header_t *header, const void *payload,
		uint32_t payload_length, call_completion_t *completion,
		capability_publication_transaction_t *completion_publication) {
	if(!endpoint || !sender_account || !header || !completion
			|| !completion_publication
			|| completion_publication->state != CAP_PUBLICATION_PREPARED
			|| (payload_length != 0 && !payload) || header->flags != 0)
		return -EINVAL;
	if(!kobject_try_get(&endpoint->object)) return -EOBJCLOSED;
	if(payload_length > endpoint->maximum_inline_bytes) {
		endpoint_object_put(endpoint);
		return -EMSGSIZE;
	}
	uint64_t charge = sizeof(endpoint_message_t) + payload_length;
	endpoint_message_t *message = endpoint_allocate((size_t)charge);
	if(!message) {
		endpoint_object_put(endpoint);
		return -ENOMEM;
	}
	if(!resource_account_try_get(endpoint->owner_account)) {
		endpoint_free(message);
		endpoint_object_put(endpoint);
		return -EOBJCLOSED;
	}
	if(!resource_account_try_get(sender_account)) {
		resource_account_release(endpoint->owner_account);
		endpoint_free(message);
		endpoint_object_put(endpoint);
		return -EOBJCLOSED;
	}
	if(!call_completion_get(completion)) {
		resource_account_release(sender_account);
		resource_account_release(endpoint->owner_account);
		endpoint_free(message);
		endpoint_object_put(endpoint);
		return -EOBJCLOSED;
	}
	int ret = resource_account_charge(endpoint->owner_account,
		endpoint->queued_message_category, charge);
	if(ret == 0) {
		ret = resource_account_charge(sender_account, sender_message_category,
			charge);
		if(ret != 0)
			endpoint_account_debit(endpoint->owner_account,
				endpoint->queued_message_category, charge);
	}
	if(ret != 0) {
		call_completion_put(completion);
		resource_account_release(sender_account);
		resource_account_release(endpoint->owner_account);
		endpoint_free(message);
		endpoint_object_put(endpoint);
		return ret;
	}
	memset(message, 0, sizeof(*message));
	message->owner_account = endpoint->owner_account;
	message->sender_account = sender_account;
	message->owner_category = endpoint->queued_message_category;
	message->sender_category = sender_message_category;
	message->charge = charge;
	message->header = *header;
	message->payload_length = payload_length;
	message->references = 1;
	message->kind = ENDPOINT_MESSAGE_CALL;
	message->completion = completion;
	if(payload_length) memcpy(message->payload, payload, payload_length);

	endpoint_wake_batch_t wakes = {.result = WAIT_RESULT_CONDITION};
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->state_flags
			& (ENDPOINT_STATE_SEND_CLOSED | ENDPOINT_STATE_RECEIVE_CLOSED))
		ret = -EOBJCLOSED;
	else if(!endpoint_send_admissible_locked(endpoint, payload_length, 0))
		ret = -EAGAIN;
	else if(!call_completion_accept_prepare(completion, clocksource_ns()))
		ret = -ETIMEDOUT;
	else {
		endpoint_send_publish_t publish = {
			.endpoint = endpoint,
			.message = message,
		};
		ret = capability_publication_commit(completion_publication,
			endpoint_send_publish, &publish);
		if(ret == 0) {
			message = NULL;
			endpoint_collect_receive_locked(endpoint, &wakes);
		}
	}
	endpoint_unlock(endpoint, flags);
	if(ret == 0) call_completion_accept(completion);
	endpoint_wake_batch_run(&wakes);
	if(message) endpoint_message_put(message);
	endpoint_object_put(endpoint);
	return ret;
}

int endpoint_receive_prepare(endpoint_t *endpoint,
		capability_table_t *target_table, uint32_t payload_capacity,
		uint32_t attachment_capacity, endpoint_receive_transaction_t *transaction,
		endpoint_receive_result_t *out_result) {
	if(!endpoint || !transaction || !out_result) return -EINVAL;
	memset(transaction, 0, sizeof(*transaction));
	memset(out_result, 0, sizeof(*out_result));
	if(!kobject_try_get(&endpoint->object)) return -EOBJCLOSED;

	endpoint_message_t *message = NULL;
	bool retained_message = false;
	int ret;
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED)
		ret = -EOBJCLOSED;
	else if(endpoint->count == 0)
		ret = endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED
			? -EOBJCLOSED : -EAGAIN;
	else {
		message = endpoint->ring[endpoint->head];
		out_result->header = message->header;
		out_result->payload_length = message->payload_length;
		out_result->attachment_count = message->attachment_count;
		out_result->slice_bytes = message->slice_bytes;
		if(message->kind != ENDPOINT_MESSAGE_DATAGRAM)
			ret = -EBADKIND;
		else if(message->receive_reserved)
			ret = -EBUSY;
		else if(message->payload_length > payload_capacity
				|| message->attachment_count > attachment_capacity)
			ret = -EMSGSIZE;
		else if(message->attachment_count != 0 && !target_table)
			ret = -EINVAL;
		else {
			message->receive_reserved = true;
			endpoint_message_get(message);
			retained_message = true;
			ret = 0;
		}
	}
	endpoint_unlock(endpoint, flags);

	cap_handle_t handles[ENDPOINT_MAX_ATTACHMENTS] = {0};
	if(ret == 0 && message->attachment_count != 0)
		ret = cap_escrow_reserve_receive(message->escrow, target_table,
			&transaction->capability_cookie, handles);
	if(ret == 0) {
		flags = endpoint_lock(endpoint);
		if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
				|| endpoint->count == 0 || endpoint->ring[endpoint->head] != message
				|| !message->receive_reserved
				|| (message->attachment_count != 0
					&& cap_escrow_validate_receive(message->escrow,
						transaction->capability_cookie) != 0)) {
			ret = -ESTALE;
		} else {
			out_result->payload = message->payload;
			for(uint32_t i = 0; i < message->attachment_count; i++) {
				cap_escrow_item_result_t item;
				if(cap_escrow_item_result(message->escrow, i, &item) != 0)
					panic("endpoint: escrow metadata unavailable");
				out_result->attachments[i].handle = handles[i];
				out_result->attachments[i].rights = item.rights;
				out_result->attachments[i].flags = item.flags;
				out_result->attachments[i].object_type
					= KOBJECT_TYPE_MEMORY_SLICE;
			}
			transaction->endpoint = endpoint;
			transaction->message = message;
			transaction->active = true;
		}
		endpoint_unlock(endpoint, flags);
	}

	if(ret != 0) {
		cap_escrow_cleanup_t cleanup = {0};
		if(transaction->capability_cookie.value != 0)
			(void)cap_escrow_abort_receive(message->escrow,
				transaction->capability_cookie, &cleanup);
		if(retained_message) {
			flags = endpoint_lock(endpoint);
			if(endpoint->count != 0 && endpoint->ring[endpoint->head] == message)
				message->receive_reserved = false;
			endpoint_unlock(endpoint, flags);
			endpoint_message_put(message);
		}
		cap_escrow_cleanup_finish(&cleanup);
		endpoint_object_put(endpoint);
	}
	return ret;
}

static void endpoint_call_reply_detached(void *context, int error) {
	(void)error;
	(void)call_completion_server_dropped(context);
}

int endpoint_call_receive_prepare(endpoint_t *endpoint,
		capability_table_t *target_table, uint32_t payload_capacity,
		uint64_t reply_rights, uint32_t reply_flags,
		endpoint_call_receive_transaction_t *transaction,
		endpoint_call_receive_result_t *out_result) {
	if(!endpoint || !target_table || !transaction || !out_result
			|| reply_rights == 0)
		return -EINVAL;
	memset(transaction, 0, sizeof(*transaction));
	memset(out_result, 0, sizeof(*out_result));
	if(!kobject_try_get(&endpoint->object)) return -EOBJCLOSED;
	endpoint_message_t *message = NULL;
	int ret;
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED) ret = -EOBJCLOSED;
	else if(endpoint->count == 0)
		ret = endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED
			? -EOBJCLOSED : -EAGAIN;
	else {
		message = endpoint->ring[endpoint->head];
		out_result->header = message->header;
		out_result->payload_length = message->payload_length;
		if(message->kind != ENDPOINT_MESSAGE_CALL) ret = -EBADKIND;
		else if(message->receive_reserved) ret = -EBUSY;
		else if(message->payload_length > payload_capacity) ret = -EMSGSIZE;
		else {
			message->receive_reserved = true;
			endpoint_message_get(message);
			ret = 0;
		}
	}
	endpoint_unlock(endpoint, flags);
	if(ret != 0) {
		endpoint_object_put(endpoint);
		return ret;
	}

	capability_publication_init(&transaction->reply_publication);
	ret = capability_publication_add_dependent_install(
		&transaction->reply_publication, target_table,
		call_completion_kobject(message->completion), reply_rights, reply_flags,
		call_completion_reply_dependency(message->completion),
		endpoint_call_reply_detached, message->completion);
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	if(ret == 0) ret = capability_publication_prepare(
		&transaction->reply_publication, installs, futures);
	if(ret == 0) {
		flags = endpoint_lock(endpoint);
		if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
				|| endpoint->count == 0
				|| endpoint->ring[endpoint->head] != message
				|| !message->receive_reserved) ret = -ESTALE;
		else {
			message->active_call_receive = transaction;
			out_result->payload = message->payload;
			out_result->reply_handle = installs[0];
			transaction->endpoint = endpoint;
			transaction->message = message;
			transaction->active = true;
		}
		endpoint_unlock(endpoint, flags);
	}
	if(ret != 0) {
		capability_publication_abort(&transaction->reply_publication,
			ret < 0 ? ret : -EIO);
		flags = endpoint_lock(endpoint);
		if(endpoint->count && endpoint->ring[endpoint->head] == message) {
			message->receive_reserved = false;
			message->active_call_receive = NULL;
		}
		endpoint_unlock(endpoint, flags);
		endpoint_message_put(message);
		endpoint_object_put(endpoint);
	}
	return ret;
}

typedef struct endpoint_call_receive_publish {
	endpoint_call_receive_transaction_t *transaction;
	endpoint_message_t *message;
	capability_batch_publish_t output_publish;
	void *output_context;
	bool binding;
} endpoint_call_receive_publish_t;

static int endpoint_call_receive_precommit(void *context) {
	endpoint_call_receive_publish_t *publish = context;
	int ret = call_completion_server_binding_precommit(
		publish->message->completion);
	if(ret != 0) return ret;
	publish->output_publish(publish->output_context);
	return 0;
}

static void endpoint_call_receive_publish(void *context) {
	endpoint_call_receive_publish_t *publish = context;
	endpoint_t *endpoint = publish->transaction->endpoint;
	endpoint_message_t *message = publish->message;
	endpoint->ring[endpoint->head] = NULL;
	endpoint->head = (endpoint->head + 1) % endpoint->queue_depth;
	endpoint->count--;
	endpoint->queued_inline_bytes -= message->payload_length;
	message->receive_reserved = false;
	message->active_call_receive = NULL;
	if(endpoint->count == 0)
		endpoint->state_flags &= ~ENDPOINT_STATE_DRAIN_PENDING;
	endpoint->state_sequence++;
	if(publish->binding)
		call_completion_server_binding_postcommit(message->completion);
}

int endpoint_call_receive_commit(
		endpoint_call_receive_transaction_t *transaction) {
	if(!transaction || !transaction->active || !transaction->endpoint
			|| !transaction->message) return -EINVAL;
	endpoint_t *endpoint = transaction->endpoint;
	endpoint_message_t *message = transaction->message;
	endpoint_wake_batch_t wakes = {.result = WAIT_RESULT_CONDITION};
	irq_flags_t flags = endpoint_lock(endpoint);
	int ret;
	if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
			|| endpoint->count == 0
			|| endpoint->ring[endpoint->head] != message
			|| !message->receive_reserved
			|| message->active_call_receive != transaction) ret = -ESTALE;
	else {
		endpoint_call_receive_publish_t publish = {
			.transaction = transaction,
			.message = message,
		};
		ret = capability_publication_commit(&transaction->reply_publication,
			endpoint_call_receive_publish, &publish);
		if(ret == 0) endpoint_collect_send_locked(endpoint, &wakes);
	}
	endpoint_unlock(endpoint, flags);
	endpoint_wake_batch_run(&wakes);
	if(ret != 0) return ret;
	transaction->active = false;
	transaction->endpoint = NULL;
	transaction->message = NULL;
	endpoint_message_put(message);
	endpoint_message_put(message);
	endpoint_object_put(endpoint);
	return 0;
}

int endpoint_call_receive_commit_phased(
		endpoint_call_receive_transaction_t *transaction,
		capability_batch_publish_t output_publish, void *output_context) {
	if(!transaction || !transaction->active || !transaction->endpoint
			|| !transaction->message || !output_publish) return -EINVAL;
	endpoint_t *endpoint = transaction->endpoint;
	endpoint_message_t *message = transaction->message;
	endpoint_wake_batch_t wakes = {.result = WAIT_RESULT_CONDITION};
	irq_flags_t flags = endpoint_lock(endpoint);
	int ret;
	if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
			|| endpoint->count == 0
			|| endpoint->ring[endpoint->head] != message
			|| !message->receive_reserved
			|| message->active_call_receive != transaction) ret = -ESTALE;
	else {
		endpoint_call_receive_publish_t publish = {
			.transaction = transaction,
			.message = message,
			.output_publish = output_publish,
			.output_context = output_context,
			.binding = true,
		};
		ret = capability_publication_commit_phased(
			&transaction->reply_publication, endpoint_call_receive_precommit,
			&publish, endpoint_call_receive_publish, &publish);
		if(ret == 0) endpoint_collect_send_locked(endpoint, &wakes);
	}
	endpoint_unlock(endpoint, flags);
	endpoint_wake_batch_run(&wakes);
	if(ret != 0) return ret;
	transaction->active = false;
	transaction->endpoint = NULL;
	transaction->message = NULL;
	endpoint_message_put(message);
	endpoint_message_put(message);
	endpoint_object_put(endpoint);
	return 0;
}

int endpoint_call_receive_bind_server(
		endpoint_call_receive_transaction_t *transaction, process_t *server) {
	if(!transaction || !transaction->active || !transaction->message || !server)
		return -EINVAL;
	return call_completion_server_binding_prepare(
		transaction->message->completion, server);
}

void endpoint_call_receive_abort(
		endpoint_call_receive_transaction_t *transaction) {
	if(!transaction || !transaction->active || !transaction->endpoint
			|| !transaction->message) return;
	endpoint_t *endpoint = transaction->endpoint;
	endpoint_message_t *message = transaction->message;
	call_completion_server_binding_abort(message->completion);
	capability_publication_abort(&transaction->reply_publication, -ECANCELED);
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->count && endpoint->ring[endpoint->head] == message) {
		message->receive_reserved = false;
		message->active_call_receive = NULL;
	}
	endpoint_unlock(endpoint, flags);
	transaction->active = false;
	transaction->endpoint = NULL;
	transaction->message = NULL;
	endpoint_message_put(message);
	endpoint_object_put(endpoint);
}

typedef struct endpoint_receive_publish {
	endpoint_receive_transaction_t *transaction;
	endpoint_message_t *message;
	capability_batch_publish_t output_publish;
	void *output_context;
} endpoint_receive_publish_t;

static int endpoint_receive_precommit(void *context) {
	endpoint_receive_publish_t *publish = context;
	publish->output_publish(publish->output_context);
	return 0;
}

static void endpoint_receive_publish(void *context) {
	endpoint_receive_publish_t *publish = context;
	endpoint_receive_transaction_t *transaction = publish->transaction;
	endpoint_t *endpoint = transaction->endpoint;
	endpoint_message_t *message = publish->message;
	endpoint->ring[endpoint->head] = NULL;
	endpoint->head = (endpoint->head + 1) % endpoint->queue_depth;
	endpoint->count--;
	endpoint->queued_inline_bytes -= message->payload_length;
	endpoint->queued_slice_bytes -= message->slice_bytes;
	message->receive_reserved = false;
	if(endpoint->count == 0)
		endpoint->state_flags &= ~ENDPOINT_STATE_DRAIN_PENDING;
	endpoint->state_sequence++;
}

int endpoint_receive_commit(endpoint_receive_transaction_t *transaction) {
	if(!transaction || !transaction->active || !transaction->endpoint
			|| !transaction->message)
		return -EINVAL;
	endpoint_t *endpoint = transaction->endpoint;
	endpoint_message_t *message = transaction->message;
	int ret;
	endpoint_wake_batch_t wakes = {.result = WAIT_RESULT_CONDITION};
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
			|| endpoint->count == 0
			|| endpoint->ring[endpoint->head] != message
			|| !message->receive_reserved) {
		ret = -ESTALE;
	} else if(message->attachment_count != 0) {
		endpoint_receive_publish_t publish = {
			.transaction = transaction,
			.message = message,
		};
		cap_escrow_cleanup_t cleanup = {0};
		ret = cap_escrow_install_receive(message->escrow,
			transaction->capability_cookie, NULL, NULL,
			endpoint_receive_publish, &publish, &cleanup);
		if(ret == 0) transaction->capability_cookie.value = 0;
		endpoint_unlock(endpoint, flags);
		cap_escrow_cleanup_finish(&cleanup);
		flags = endpoint_lock(endpoint);
	} else {
		endpoint_receive_publish(&(endpoint_receive_publish_t) {
			.transaction = transaction,
			.message = message,
		});
		ret = 0;
	}
	if(ret == 0) endpoint_collect_send_locked(endpoint, &wakes);
	if(ret == 0 && endpoint->count == 0
			&& endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED) {
		wakes.result = WAIT_RESULT_CLOSED;
		endpoint_collect_all_locked(endpoint, &endpoint->receive_waiters,
			&wakes);
	}
	endpoint_unlock(endpoint, flags);
	endpoint_wake_batch_run(&wakes);
	if(ret != 0) return ret;

	transaction->active = false;
	transaction->endpoint = NULL;
	transaction->message = NULL;
	endpoint_message_put(message);
	endpoint_message_put(message);
	endpoint_object_put(endpoint);
	return 0;
}

int endpoint_receive_commit_phased(endpoint_receive_transaction_t *transaction,
		capability_batch_publish_t output_publish, void *output_context) {
	if(!transaction || !transaction->active || !transaction->endpoint
			|| !transaction->message || !output_publish)
		return -EINVAL;
	endpoint_t *endpoint = transaction->endpoint;
	endpoint_message_t *message = transaction->message;
	int ret;
	endpoint_wake_batch_t wakes = {.result = WAIT_RESULT_CONDITION};
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
			|| endpoint->count == 0
			|| endpoint->ring[endpoint->head] != message
			|| !message->receive_reserved) {
		ret = -ESTALE;
	} else {
		endpoint_receive_publish_t publish = {
			.transaction = transaction,
			.message = message,
			.output_publish = output_publish,
			.output_context = output_context,
		};
		if(message->attachment_count != 0) {
			cap_escrow_cleanup_t cleanup = {0};
			ret = cap_escrow_install_receive(message->escrow,
				transaction->capability_cookie, endpoint_receive_precommit,
				&publish, endpoint_receive_publish, &publish, &cleanup);
			if(ret == 0) transaction->capability_cookie.value = 0;
			endpoint_unlock(endpoint, flags);
			cap_escrow_cleanup_finish(&cleanup);
			flags = endpoint_lock(endpoint);
		}
		else {
			ret = endpoint_receive_precommit(&publish);
			if(ret == 0) endpoint_receive_publish(&publish);
		}
	}
	if(ret == 0) endpoint_collect_send_locked(endpoint, &wakes);
	if(ret == 0 && endpoint->count == 0
			&& endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED) {
		wakes.result = WAIT_RESULT_CLOSED;
		endpoint_collect_all_locked(endpoint, &endpoint->receive_waiters,
			&wakes);
	}
	endpoint_unlock(endpoint, flags);
	endpoint_wake_batch_run(&wakes);
	if(ret != 0) return ret;

	transaction->active = false;
	transaction->endpoint = NULL;
	transaction->message = NULL;
	endpoint_message_put(message);
	endpoint_message_put(message);
	endpoint_object_put(endpoint);
	return 0;
}

void endpoint_receive_abort(endpoint_receive_transaction_t *transaction) {
	if(!transaction || !transaction->active || !transaction->endpoint
			|| !transaction->message)
		return;
	endpoint_t *endpoint = transaction->endpoint;
	endpoint_message_t *message = transaction->message;
	cap_escrow_cleanup_t cleanup = {0};
	irq_flags_t flags = endpoint_lock(endpoint);
	if(message->attachment_count != 0)
		(void)cap_escrow_abort_receive(message->escrow,
			transaction->capability_cookie, &cleanup);
	if(endpoint->count != 0 && endpoint->ring[endpoint->head] == message)
		message->receive_reserved = false;
	endpoint_unlock(endpoint, flags);
	cap_escrow_cleanup_finish(&cleanup);
	transaction->active = false;
	transaction->endpoint = NULL;
	transaction->message = NULL;
	endpoint_message_put(message);
	endpoint_object_put(endpoint);
}

int endpoint_receive(endpoint_t *endpoint, void *payload,
		uint32_t payload_capacity, endpoint_message_header_t *out_header,
		uint32_t *out_payload_length) {
	if(!endpoint || !out_header || !out_payload_length
			|| (payload_capacity != 0 && !payload))
		return -EINVAL;
	endpoint_receive_transaction_t transaction = {0};
	endpoint_receive_result_t result;
	int ret = endpoint_receive_prepare(endpoint, NULL, payload_capacity, 0,
		&transaction, &result);
	if(ret == -EMSGSIZE) *out_payload_length = result.payload_length;
	if(ret != 0) return ret;
	*out_header = result.header;
	*out_payload_length = result.payload_length;
	if(result.payload_length != 0)
		memcpy(payload, result.payload, result.payload_length);
	ret = endpoint_receive_commit(&transaction);
	if(ret != 0) endpoint_receive_abort(&transaction);
	return ret;
}

static int endpoint_shutdown_internal(endpoint_t *endpoint, uint32_t flags,
		bool owner_death) {
	if(!endpoint || flags == 0
			|| flags & ~(ENDPOINT_SHUTDOWN_SEND
				| ENDPOINT_SHUTDOWN_RECEIVE))
		return -EINVAL;
	if(!kobject_try_get(&endpoint->object)) return -EOBJCLOSED;

	endpoint_message_t *messages = NULL;
	endpoint_wake_batch_t send_wakes = {.result = WAIT_RESULT_CLOSED};
	endpoint_wake_batch_t receive_wakes = {.result = WAIT_RESULT_CLOSED};
	irq_flags_t lock_flags = endpoint_lock(endpoint);
	uint16_t old_state = endpoint->state_flags;
	uint32_t old_lifecycle = atomic_load(&endpoint->object.lifecycle,
		ATOMIC_RELAXED);
	if(owner_death)
		endpoint->state_flags |= ENDPOINT_STATE_OWNER_DEATH_TRIGGERED;
	if(flags & ENDPOINT_SHUTDOWN_SEND) {
		endpoint->state_flags |= ENDPOINT_STATE_SEND_CLOSED;
		if(endpoint->count != 0)
			endpoint->state_flags |= ENDPOINT_STATE_DRAIN_PENDING;
	}
	if(endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED)
		endpoint_collect_all_locked(endpoint, &endpoint->send_waiters,
			&send_wakes);
	if(endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED
			&& endpoint->count == 0)
		endpoint_collect_all_locked(endpoint, &endpoint->receive_waiters,
			&receive_wakes);
	if(flags & ENDPOINT_SHUTDOWN_RECEIVE) {
		if(old_lifecycle == KOBJECT_LIVE)
			(void)kobject_begin_close(&endpoint->object);
		endpoint->state_flags |= ENDPOINT_STATE_SEND_CLOSED
			| ENDPOINT_STATE_RECEIVE_CLOSED
			| ENDPOINT_STATE_DISCARD_COMPLETED;
		endpoint->state_flags &= ~ENDPOINT_STATE_DRAIN_PENDING;
		messages = endpoint_detach_messages_locked(endpoint);
		endpoint_collect_all_locked(endpoint, &endpoint->receive_waiters,
			&receive_wakes);
		atomic_store(&endpoint->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
	}
	uint32_t new_lifecycle = atomic_load(&endpoint->object.lifecycle,
		ATOMIC_RELAXED);
	if(endpoint->state_flags != old_state || new_lifecycle != old_lifecycle)
		endpoint->state_sequence++;
	endpoint_unlock(endpoint, lock_flags);

	endpoint_wake_batch_run(&send_wakes);
	endpoint_wake_batch_run(&receive_wakes);
	endpoint_message_list_release(messages);
	endpoint_object_put(endpoint);
	return 0;
}

int endpoint_shutdown(endpoint_t *endpoint, uint32_t flags) {
	return endpoint_shutdown_internal(endpoint, flags, false);
}

int endpoint_owner_dead(endpoint_t *endpoint) {
	return endpoint_shutdown_internal(endpoint,
		ENDPOINT_SHUTDOWN_SEND | ENDPOINT_SHUTDOWN_RECEIVE, true);
}

static lifetime_death_result_t endpoint_owner_death_callback(
		kobject_t *subscriber, void *context) {
	(void)context;
	endpoint_t *endpoint = endpoint_from_kobject(subscriber);
	if(!endpoint || endpoint_owner_dead(endpoint) != 0)
		panic("endpoint: owner death callback failed");
	return LIFETIME_DEATH_COMPLETE;
}

int endpoint_bind_owner(endpoint_t *endpoint, process_t *owner) {
	if(!endpoint || !owner) return -EINVAL;
	process_state_t state = process_state_load(owner);
	if(state != PROCESS_INERT && state != PROCESS_ACTIVE) return -EPEERDEAD;
	return lifetime_anchor_bind(&owner->lifetime_anchor,
		&endpoint->owner_subscription, &endpoint->object,
		endpoint_owner_death_callback, NULL);
}

void endpoint_unbind_owner(endpoint_t *endpoint) {
	if(endpoint)
		lifetime_subscription_unbind(&endpoint->owner_subscription);
}

int endpoint_inspect(endpoint_t *endpoint, endpoint_inspect_t *out_inspect) {
	if(!endpoint || !out_inspect) return -EINVAL;
	if(!kobject_try_get(&endpoint->object)) return -EOBJCLOSED;

	irq_flags_t flags = endpoint_lock(endpoint);
	uint32_t lifecycle = atomic_load(&endpoint->object.lifecycle,
		ATOMIC_RELAXED);
	out_inspect->lifecycle = lifecycle == KOBJECT_LIVE
		? ENDPOINT_LIFECYCLE_LIVE
		: lifecycle == KOBJECT_CLOSING
			? ENDPOINT_LIFECYCLE_CLOSING : ENDPOINT_LIFECYCLE_DEAD;
	out_inspect->state_flags = endpoint->state_flags;
	out_inspect->queue_count = endpoint->count;
	out_inspect->queue_depth = endpoint->queue_depth;
	out_inspect->queued_inline_bytes = endpoint->queued_inline_bytes;
	out_inspect->queued_slice_bytes = endpoint->queued_slice_bytes;
	out_inspect->send_waiter_count = endpoint->send_waiter_count;
	out_inspect->receive_waiter_count = endpoint->receive_waiter_count;
	out_inspect->state_sequence = endpoint->state_sequence;
	endpoint_unlock(endpoint, flags);

	endpoint_object_put(endpoint);
	return 0;
}

void endpoint_waiter_init(endpoint_waiter_t *waiter) {
	if(!waiter) return;
	memset(waiter, 0, sizeof(*waiter));
	list_init(&waiter->node);
}

int endpoint_waiter_attach(endpoint_t *endpoint, endpoint_waiter_t *waiter,
		endpoint_wait_kind_t kind, uint32_t inline_length, uint64_t slice_bytes,
		endpoint_wait_wake_t wake, void *wake_context) {
	if(!endpoint || !waiter || !wake || waiter->attached
			|| (kind != ENDPOINT_WAIT_SEND && kind != ENDPOINT_WAIT_RECEIVE))
		return -EINVAL;
	irq_flags_t flags = endpoint_lock(endpoint);
	int ret = 0;
	if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
			|| (kind == ENDPOINT_WAIT_SEND
				&& endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED)
			|| (kind == ENDPOINT_WAIT_RECEIVE && endpoint->count == 0
				&& endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED))
		ret = -EOBJCLOSED;
	else if((kind == ENDPOINT_WAIT_SEND
			&& endpoint_send_admissible_locked(endpoint, inline_length,
				slice_bytes))
			|| (kind == ENDPOINT_WAIT_RECEIVE && endpoint->count != 0))
		ret = 1;
	else {
		uint32_t *count = kind == ENDPOINT_WAIT_SEND
			? &endpoint->send_waiter_count : &endpoint->receive_waiter_count;
		if(*count >= ENDPOINT_MAX_WAITERS) ret = -ENOSPC;
		else {
			waiter->endpoint = endpoint;
			waiter->wake = wake;
			waiter->wake_context = wake_context;
			waiter->inline_length = inline_length;
			waiter->slice_bytes = slice_bytes;
			waiter->kind = kind;
			waiter->attached = true;
			list_append(kind == ENDPOINT_WAIT_SEND ? &endpoint->send_waiters
				: &endpoint->receive_waiters, &waiter->node);
			(*count)++;
		}
	}
	endpoint_unlock(endpoint, flags);
	return ret;
}

void endpoint_waiter_detach(endpoint_waiter_t *waiter) {
	if(!waiter) return;
	endpoint_t *endpoint = waiter->endpoint;
	if(endpoint) {
		irq_flags_t flags = endpoint_lock(endpoint);
		if(waiter->attached && waiter->endpoint == endpoint) {
		list_remove(&waiter->node);
		list_init(&waiter->node);
		waiter->attached = false;
		waiter->endpoint = NULL;
		if(waiter->kind == ENDPOINT_WAIT_SEND) endpoint->send_waiter_count--;
		else endpoint->receive_waiter_count--;
		}
		endpoint_unlock(endpoint, flags);
	}
	while(atomic_load(&waiter->readers, ATOMIC_ACQUIRE) != 0)
		asm volatile("pause");
}

int endpoint_waiter_attach_operation(endpoint_t *endpoint,
		endpoint_waiter_t *waiter, endpoint_wait_kind_t kind,
		const endpoint_send_shape_t *shape, wait_operation_t *operation,
		wait_operation_participant_t *participant,
		wait_operation_detach_t detach, bool terminal_ready) {
	if(!endpoint || !waiter || !operation || !participant || !detach
			|| waiter->attached
			|| waiter->operation
			|| (kind != ENDPOINT_WAIT_SEND && kind != ENDPOINT_WAIT_RECEIVE))
		return -EINVAL;
	irq_flags_t flags = endpoint_lock(endpoint);
	int ret = kind == ENDPOINT_WAIT_SEND
		? endpoint_send_shape_validate_locked(endpoint, shape) : 0;
	if(ret == 0) ret = wait_operation_participant_attach(operation,
		participant, detach);
	uint32_t inline_length = shape ? shape->inline_length : 0;
	uint64_t slice_bytes = shape ? shape->slice_bytes : 0;
	if(ret == 0 && (endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
			|| (kind == ENDPOINT_WAIT_SEND
				&& endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED)
			|| (kind == ENDPOINT_WAIT_RECEIVE && endpoint->count == 0
				&& endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED))) {
		(void)wait_operation_participant_settle(participant);
		ret = terminal_ready ? 1 : -EOBJCLOSED;
	} else if(ret == 0 && ((kind == ENDPOINT_WAIT_SEND
			&& endpoint_send_admissible_locked(endpoint, inline_length,
				slice_bytes))
			|| (kind == ENDPOINT_WAIT_RECEIVE && endpoint->count != 0))) {
		(void)wait_operation_participant_settle(participant);
		ret = 1;
	} else if(ret == 0) {
		uint32_t *count = kind == ENDPOINT_WAIT_SEND
			? &endpoint->send_waiter_count : &endpoint->receive_waiter_count;
		if(*count >= ENDPOINT_MAX_WAITERS) ret = -ENOSPC;
		else {
			waiter->endpoint = endpoint;
			waiter->operation = operation;
			waiter->operation_participant = participant;
			waiter->inline_length = inline_length;
			waiter->attachment_count = shape ? shape->attachment_count : 0;
			waiter->slice_bytes = slice_bytes;
			waiter->kind = kind;
			waiter->attached = true;
			list_append(kind == ENDPOINT_WAIT_SEND ? &endpoint->send_waiters
				: &endpoint->receive_waiters, &waiter->node);
			(*count)++;
		}
	}
	if(ret < 0 && participant->operation)
		(void)wait_operation_participant_settle(participant);
	endpoint_unlock(endpoint, flags);
	return ret;
}

bool endpoint_waiter_try_detach_operation(endpoint_waiter_t *waiter) {
	if(!waiter) return true;
	if(atomic_load(&waiter->operation_callback_owned, ATOMIC_ACQUIRE) != 0)
		return false;
	if(!waiter->operation) return true;
	endpoint_t *endpoint = waiter->endpoint;
	if(endpoint) {
		irq_flags_t flags = endpoint_lock(endpoint);
		if(waiter->attached && waiter->endpoint == endpoint) {
			list_remove(&waiter->node);
			list_init(&waiter->node);
			waiter->attached = false;
			waiter->endpoint = NULL;
			if(waiter->kind == ENDPOINT_WAIT_SEND) endpoint->send_waiter_count--;
			else endpoint->receive_waiter_count--;
			waiter->operation = NULL;
			waiter->operation_participant = NULL;
		}
		endpoint_unlock(endpoint, flags);
	}
	return atomic_load(&waiter->operation_callback_owned, ATOMIC_ACQUIRE) == 0;
}

int endpoint_send_shape_validate(endpoint_t *endpoint,
		const endpoint_send_shape_t *shape) {
	if(!endpoint) return -EINVAL;
	irq_flags_t flags = endpoint_lock(endpoint);
	int ret = endpoint_send_shape_validate_locked(endpoint, shape);
	endpoint_unlock(endpoint, flags);
	return ret;
}

bool endpoint_wait_is_ready(endpoint_t *endpoint, endpoint_wait_kind_t kind,
		const endpoint_send_shape_t *shape, bool terminal_ready) {
	if(!endpoint || (kind != ENDPOINT_WAIT_SEND
			&& kind != ENDPOINT_WAIT_RECEIVE))
		return false;
	irq_flags_t flags = endpoint_lock(endpoint);
	bool terminal = endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
		|| (kind == ENDPOINT_WAIT_SEND
			&& endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED)
		|| (kind == ENDPOINT_WAIT_RECEIVE && endpoint->count == 0
			&& endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED);
	bool ready = terminal_ready && terminal;
	if(!terminal && kind == ENDPOINT_WAIT_RECEIVE) ready = endpoint->count != 0;
	if(!terminal && kind == ENDPOINT_WAIT_SEND
			&& endpoint_send_shape_validate_locked(endpoint, shape) == 0)
		ready = endpoint_send_admissible_locked(endpoint, shape->inline_length,
			shape->slice_bytes);
	endpoint_unlock(endpoint, flags);
	return ready;
}

kobject_t *endpoint_kobject(endpoint_t *endpoint) {
	return endpoint ? &endpoint->object : NULL;
}

endpoint_t *endpoint_from_kobject(kobject_t *object) {
	if(!object || object->type != KOBJECT_TYPE_ENDPOINT) return NULL;
	return container_of(object, endpoint_t, object);
}

bool endpoint_try_get(endpoint_t *endpoint) {
	return endpoint && kobject_try_get(&endpoint->object);
}

void endpoint_put(endpoint_t *endpoint) {
	if(endpoint) endpoint_object_put(endpoint);
}
