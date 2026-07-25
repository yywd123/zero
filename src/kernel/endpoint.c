#include <kernel/endpoint.h>
#include <kernel/process.h>

#include <mm/kmalloc.h>
#include <mm/memory_slice.h>

#include <utils/atomic.h>
#include <utils/debug.h>
#include <utils/lock.h>
#include <utils/memutils.h>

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
	capability_batch_transaction_t capabilities;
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
	process_t *owner_process;
	list_node_t owner_node;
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

static void endpoint_collect_waiter_locked(endpoint_t *endpoint,
		endpoint_waiter_t *waiter, endpoint_wake_batch_t *batch) {
	list_remove(&waiter->node);
	waiter->attached = false;
	waiter->endpoint = NULL;
	atomic_add_fetch(&waiter->readers, 1, ATOMIC_RELAXED);
	if(waiter->kind == ENDPOINT_WAIT_SEND) endpoint->send_waiter_count--;
	else endpoint->receive_waiter_count--;
	batch->waiters[batch->count++] = waiter;
}

static void endpoint_wake_batch_run(endpoint_wake_batch_t *batch) {
	for(uint32_t i = 0; i < batch->count; i++) {
		endpoint_waiter_t *waiter = batch->waiters[i];
		waiter->wake(waiter->wake_context, batch->result);
		atomic_sub_fetch(&waiter->readers, 1, ATOMIC_RELEASE);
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
	list_node_t *node;
	list_for_each(node, &endpoint->send_waiters) {
		endpoint_waiter_t *waiter = container_of(node, endpoint_waiter_t, node);
		if(!endpoint_send_admissible_locked(endpoint, waiter->inline_length,
				waiter->slice_bytes))
			continue;
		endpoint_collect_waiter_locked(endpoint, waiter, batch);
		return;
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
	if(message->capabilities.state == CAP_BATCH_TRANSACTION_ESCROW)
		capability_batch_discard(&message->capabilities);
	else if(message->capabilities.state == CAP_BATCH_TRANSACTION_PREPARED)
		capability_batch_abort(&message->capabilities);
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
		capability_batch_discard(&messages->capabilities);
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
		if(message->capabilities.active_receive)
			capability_batch_receive_abort(
				message->capabilities.active_receive);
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
	if(!resource_account_try_get(owner_account)) return -EPIPE;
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
	list_init(&endpoint->owner_node);
	list_init(&endpoint->send_waiters);
	list_init(&endpoint->receive_waiters);
	*out_endpoint = endpoint;
	return 0;
}

typedef struct endpoint_send_publish {
	endpoint_t *endpoint;
	endpoint_message_t *message;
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
}

static int endpoint_transaction_slice_bytes(
		capability_batch_transaction_t *transaction, uint64_t *out_bytes) {
	if(!transaction || transaction->state != CAP_BATCH_TRANSACTION_PREPARED
			|| transaction->count == 0
			|| transaction->count > ENDPOINT_MAX_ATTACHMENTS)
		return -EINVAL;
	uint64_t bytes = 0;
	for(uint32_t i = 0; i < transaction->count; i++) {
		kobject_t *object = transaction->records[i].authority.object;
		if(!object || object->type != KOBJECT_TYPE_MEMORY_SLICE)
			return -EINVAL;
		memory_slice_t *slice = container_of(object, memory_slice_t, object);
		if(slice->length > UINT64_MAX - bytes) return -EOVERFLOW;
		bytes += slice->length;
	}
	*out_bytes = bytes;
	return 0;
}

static int endpoint_send_internal(endpoint_t *endpoint,
		resource_account_t *sender_account,
		size_t sender_message_category, const endpoint_message_header_t *header,
		const void *payload, uint32_t payload_length,
		capability_batch_transaction_t *transaction) {
	if(!endpoint || !sender_account || !header
			|| (payload_length != 0 && !payload))
		return -EINVAL;
	if(header->flags != 0) return -EINVAL;
	if(!kobject_try_get(&endpoint->object)) return -EPIPE;
	if(payload_length > endpoint->maximum_inline_bytes) {
		endpoint_object_put(endpoint);
		return -EMSGSIZE;
	}
	uint32_t attachment_count = 0;
	uint64_t slice_bytes = 0;
	if(transaction) {
		int ret = endpoint_transaction_slice_bytes(transaction, &slice_bytes);
		if(ret != 0) {
			endpoint_object_put(endpoint);
			return ret;
		}
		attachment_count = transaction->count;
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
		return -EPIPE;
	}
	if(!resource_account_try_get(sender_account)) {
		resource_account_release(endpoint->owner_account);
		endpoint_free(message);
		endpoint_object_put(endpoint);
		return -EPIPE;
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
	memset(&message->capabilities, 0, sizeof(message->capabilities));
	if(payload_length != 0)
		memcpy(message->payload, payload, payload_length);
	if(transaction) {
		ret = capability_batch_take_prepared(&message->capabilities,
			transaction);
		if(ret != 0) {
			endpoint_message_put(message);
			endpoint_object_put(endpoint);
			return ret;
		}
	}

	endpoint_wake_batch_t wakes = {.result = WAIT_RESULT_CONDITION};
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->state_flags
			& (ENDPOINT_STATE_SEND_CLOSED | ENDPOINT_STATE_RECEIVE_CLOSED))
		ret = -EPIPE;
	else if(endpoint->count == endpoint->queue_depth
			|| payload_length > endpoint->maximum_queued_inline_bytes
				- endpoint->queued_inline_bytes
			|| slice_bytes > endpoint->maximum_queued_slice_bytes
				- endpoint->queued_slice_bytes)
		ret = -EAGAIN;
	else {
		if(transaction) {
			endpoint_send_publish_t publish = {
				.endpoint = endpoint,
				.message = message,
			};
			ret = capability_batch_commit_send(&message->capabilities,
				endpoint_send_publish, &publish);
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
	endpoint_wake_batch_run(&wakes);

	if(message && transaction
			&& message->capabilities.state == CAP_BATCH_TRANSACTION_PREPARED) {
		int take_ret = capability_batch_take_prepared(transaction,
			&message->capabilities);
		if(take_ret != 0) panic("endpoint: prepared transaction return failed");
	}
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
		uint32_t payload_length, capability_batch_transaction_t *transaction) {
	if(!transaction) return -EINVAL;
	return endpoint_send_internal(endpoint, sender_account,
		sender_message_category, header, payload, payload_length, transaction);
}

int endpoint_receive_prepare(endpoint_t *endpoint,
		capability_table_t *target_table, uint32_t payload_capacity,
		uint32_t attachment_capacity, endpoint_receive_transaction_t *transaction,
		endpoint_receive_result_t *out_result) {
	if(!endpoint || !transaction || !out_result) return -EINVAL;
	memset(transaction, 0, sizeof(*transaction));
	memset(out_result, 0, sizeof(*out_result));
	if(!kobject_try_get(&endpoint->object)) return -EPIPE;

	endpoint_message_t *message = NULL;
	bool retained_message = false;
	int ret;
	irq_flags_t flags = endpoint_lock(endpoint);
	if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED)
		ret = -EPIPE;
	else if(endpoint->count == 0)
		ret = endpoint->state_flags & ENDPOINT_STATE_SEND_CLOSED
			? -EPIPE : -EAGAIN;
	else {
		message = endpoint->ring[endpoint->head];
		out_result->header = message->header;
		out_result->payload_length = message->payload_length;
		out_result->attachment_count = message->attachment_count;
		out_result->slice_bytes = message->slice_bytes;
		if(message->receive_reserved)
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
		ret = capability_batch_receive_prepare(&message->capabilities,
			target_table, &transaction->capability_receive, handles);
	if(ret == 0) {
		flags = endpoint_lock(endpoint);
		if(endpoint->state_flags & ENDPOINT_STATE_RECEIVE_CLOSED
				|| endpoint->count == 0 || endpoint->ring[endpoint->head] != message
				|| !message->receive_reserved
				|| (message->attachment_count != 0
					&& transaction->capability_receive.state
						!= CAP_BATCH_RECEIVE_RESERVED)) {
			ret = -ESTALE;
		} else {
			out_result->payload = message->payload;
			for(uint32_t i = 0; i < message->attachment_count; i++) {
				capability_batch_record_t *record
					= &message->capabilities.records[i];
				out_result->attachments[i].handle = handles[i];
				out_result->attachments[i].rights = record->item.rights;
				out_result->attachments[i].flags = record->item.flags;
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
		if(transaction->capability_receive.state == CAP_BATCH_RECEIVE_RESERVED)
			capability_batch_receive_abort(&transaction->capability_receive);
		if(retained_message) {
			flags = endpoint_lock(endpoint);
			if(endpoint->count != 0 && endpoint->ring[endpoint->head] == message)
				message->receive_reserved = false;
			endpoint_unlock(endpoint, flags);
			endpoint_message_put(message);
		}
		endpoint_object_put(endpoint);
	}
	return ret;
}

typedef struct endpoint_receive_publish {
	endpoint_receive_transaction_t *transaction;
	endpoint_message_t *message;
} endpoint_receive_publish_t;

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
		ret = capability_batch_receive_commit(&transaction->capability_receive,
			endpoint_receive_publish, &publish);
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

void endpoint_receive_abort(endpoint_receive_transaction_t *transaction) {
	if(!transaction || !transaction->active || !transaction->endpoint
			|| !transaction->message)
		return;
	endpoint_t *endpoint = transaction->endpoint;
	endpoint_message_t *message = transaction->message;
	irq_flags_t flags = endpoint_lock(endpoint);
	if(message->attachment_count != 0)
		capability_batch_receive_abort(&transaction->capability_receive);
	if(endpoint->count != 0 && endpoint->ring[endpoint->head] == message)
		message->receive_reserved = false;
	endpoint_unlock(endpoint, flags);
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
	if(!kobject_try_get(&endpoint->object)) return -EPIPE;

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

int endpoint_bind_owner(endpoint_t *endpoint, process_t *owner) {
	if(!endpoint || !owner) return -EINVAL;
	if(!endpoint_try_get(endpoint)) return -EPIPE;
	irq_flags_t flags = ranked_spinlock_acquire(&owner->state_lock);
	process_state_t state = process_state_load(owner);
	int ret = 0;
	if(state != PROCESS_INERT && state != PROCESS_ACTIVE)
		ret = -EPIPE;
	else if(endpoint->owner_process)
		ret = -EALREADY;
	else {
		endpoint->owner_process = owner;
		list_append(&owner->owned_endpoints, &endpoint->owner_node);
	}
	ranked_spinlock_release(&owner->state_lock, flags);
	if(ret != 0) endpoint_put(endpoint);
	return ret;
}

void endpoint_unbind_owner(endpoint_t *endpoint) {
	if(!endpoint) return;
	process_t *owner = endpoint->owner_process;
	if(!owner) return;
	bool detached = false;
	irq_flags_t flags = ranked_spinlock_acquire(&owner->state_lock);
	if(endpoint->owner_process == owner) {
		list_remove(&endpoint->owner_node);
		list_init(&endpoint->owner_node);
		endpoint->owner_process = NULL;
		detached = true;
	}
	ranked_spinlock_release(&owner->state_lock, flags);
	if(detached) endpoint_put(endpoint);
}

void endpoint_shutdown_process_owned(process_t *owner) {
	if(!owner) return;
	list_node_t detached;
	list_init(&detached);
	irq_flags_t flags = ranked_spinlock_acquire(&owner->state_lock);
	while(!list_empty(&owner->owned_endpoints)) {
		list_node_t *node = list_pop(&owner->owned_endpoints);
		endpoint_t *endpoint = container_of(node, endpoint_t, owner_node);
		endpoint->owner_process = NULL;
		list_append(&detached, node);
	}
	ranked_spinlock_release(&owner->state_lock, flags);

	list_node_t *node;
	while((node = list_pop(&detached)) != NULL) {
		endpoint_t *endpoint = container_of(node, endpoint_t, owner_node);
		list_init(&endpoint->owner_node);
		(void)endpoint_owner_dead(endpoint);
		endpoint_put(endpoint);
	}
}

int endpoint_inspect(endpoint_t *endpoint, endpoint_inspect_t *out_inspect) {
	if(!endpoint || !out_inspect) return -EINVAL;
	if(!kobject_try_get(&endpoint->object)) return -EPIPE;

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
		ret = -EPIPE;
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
