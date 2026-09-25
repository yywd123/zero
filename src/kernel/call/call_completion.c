#include <kernel/call_completion.h>
#include <kernel/deadline.h>
#include <kernel/lifetime_anchor.h>
#include <kernel/process.h>

#include <kernel/panic.h>

#include <utils/atomic.h>
#include <utils/memutils.h>

typedef enum call_server_binding_state {
	CALL_SERVER_BINDING_UNBOUND = 0,
	CALL_SERVER_BINDING_PREPARED,
	CALL_SERVER_BINDING_COMMITTING,
	CALL_SERVER_BINDING_COMMITTED,
} call_server_binding_state_t;

struct call_completion {
	wait_operation_t operation;
	kobject_t object;
	capability_dependency_t reply_dependency;
	deadline_node_t deadline;
	wait_operation_participant_t deadline_participant;
	lifetime_subscription_t server_subscription;
	wait_operation_participant_t server_participant;
	uint64_t deadline_generation;
	bool deadline_charged;
	bool deadline_reserved;
	call_server_binding_state_t server_binding_state;
	bool server_death_pending;
	irq_spinlock_t lock;
	int64_t status;
	uint32_t inline_length;
	uint8_t inline_bytes[CALL_COMPLETION_MAX_INLINE_BYTES];
};

static irq_flags_t call_lock(call_completion_t *completion) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&completion->lock);
	return 0;
#else
	return irq_spinlock_acquire(&completion->lock);
#endif
}

static void call_unlock(call_completion_t *completion, irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&completion->lock);
#else
	irq_spinlock_release(&completion->lock, flags);
#endif
}

static void call_release(wait_operation_t *operation) {
	call_completion_t *completion = container_of(operation, call_completion_t,
		operation);
	if(completion->deadline_charged
			&& resource_account_debit(operation->account, RESOURCE_DEADLINES, 1)
				!= 0)
		panic("call completion: deadline charge mismatch");
}

static void call_deadline_detach(wait_operation_participant_t *participant) {
	call_completion_t *completion = container_of(participant, call_completion_t,
		deadline_participant);
	if(deadline_try_detach(&completion->deadline,
			completion->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void call_deadline_expire(void *context, uint64_t generation) {
	call_completion_t *completion = context;
	if(completion->deadline_generation == generation)
		(void)call_completion_timeout(completion);
}

static bool call_complete_locked(call_completion_t *completion,
	call_completion_terminal_t terminal, int32_t error, int64_t status,
	const void *inline_bytes, uint32_t inline_length);

static lifetime_death_result_t call_server_death(kobject_t *subscriber,
		void *context) {
	(void)context;
	call_completion_t *completion = call_completion_from_kobject(subscriber);
	if(!completion) return LIFETIME_DEATH_COMPLETE;
	irq_flags_t flags = call_lock(completion);
	switch(completion->server_binding_state) {
	case CALL_SERVER_BINDING_PREPARED:
	case CALL_SERVER_BINDING_COMMITTING:
		completion->server_death_pending = true;
		break;
	case CALL_SERVER_BINDING_COMMITTED:
		(void)call_complete_locked(completion, CALL_COMPLETION_SERVER_DEAD,
			-EPEERDEAD, 0, NULL, 0);
		break;
	case CALL_SERVER_BINDING_UNBOUND:
		break;
	}
	call_unlock(completion, flags);
	return LIFETIME_DEATH_COMPLETE;
}

static void call_server_detach(wait_operation_participant_t *participant) {
	call_completion_t *completion = container_of(participant, call_completion_t,
		server_participant);
	lifetime_subscription_unbind(&completion->server_subscription);
	(void)wait_operation_participant_settle(participant);
}

static void call_object_release(kobject_t *object) {
	call_completion_t *completion = container_of(object, call_completion_t,
		object);
	wait_operation_put(&completion->operation);
}

int call_completion_create(resource_account_t *account,
		call_completion_t **out_completion) {
	if(out_completion) *out_completion = NULL;
	if(!account || !out_completion) return -EINVAL;
	wait_operation_t *operation = NULL;
	int ret = wait_operation_create(account, sizeof(call_completion_t),
		call_release, &operation);
	if(ret != 0) return ret;
	call_completion_t *completion = container_of(operation, call_completion_t,
		operation);
	kobject_init(&completion->object, KOBJECT_TYPE_CALL_COMPLETION,
		call_object_release);
	capability_dependency_init(&completion->reply_dependency);
	deadline_node_init(&completion->deadline);
	lifetime_subscription_init(&completion->server_subscription);
	*out_completion = completion;
	return 0;
}

bool call_completion_get(call_completion_t *completion) {
	return completion && kobject_try_get(&completion->object);
}

void call_completion_put(call_completion_t *completion) {
	if(completion) kobject_put(&completion->object);
}

static bool call_complete_locked(call_completion_t *completion,
		call_completion_terminal_t terminal, int32_t error, int64_t status,
		const void *inline_bytes, uint32_t inline_length) {
	if(terminal == CALL_COMPLETION_PENDING
			|| terminal > CALL_COMPLETION_SERVER_DROPPED
			|| inline_length > CALL_COMPLETION_MAX_INLINE_BYTES
			|| (inline_length != 0 && !inline_bytes))
		return false;
	if(wait_operation_result(&completion->operation, NULL) != WAIT_RESULT_NONE) {
		return false;
	}
	completion->status = status;
	completion->inline_length = inline_length;
	if(inline_length) memcpy(completion->inline_bytes, inline_bytes,
		inline_length);
	wait_result_t result = terminal == CALL_COMPLETION_REPLIED
		? WAIT_RESULT_CONDITION
		: terminal == CALL_COMPLETION_CANCELED ? WAIT_RESULT_CANCELED
		: terminal == CALL_COMPLETION_TIMED_OUT ? WAIT_RESULT_TIMEOUT
		: WAIT_RESULT_CLOSED;
	bool won = wait_operation_complete(&completion->operation, result,
		(int32_t)terminal);
	if(won && error)
		completion->status = error;
	return won;
}

static bool call_complete(call_completion_t *completion,
		call_completion_terminal_t terminal, int32_t error, int64_t status,
		const void *inline_bytes, uint32_t inline_length) {
	if(!completion) return false;
	irq_flags_t flags = call_lock(completion);
	bool won = call_complete_locked(completion, terminal, error, status,
		inline_bytes, inline_length);
	call_unlock(completion, flags);
	return won;
}

bool call_completion_reply(call_completion_t *completion, int64_t status,
		const void *inline_bytes, uint32_t inline_length) {
	return call_complete(completion, CALL_COMPLETION_REPLIED, 0, status,
		inline_bytes, inline_length);
}

bool call_completion_cancel(call_completion_t *completion) {
	return call_complete(completion, CALL_COMPLETION_CANCELED, -ECANCELED, 0,
		NULL, 0);
}

bool call_completion_timeout(call_completion_t *completion) {
	return call_complete(completion, CALL_COMPLETION_TIMED_OUT, -ETIMEDOUT, 0,
		NULL, 0);
}

bool call_completion_server_dead(call_completion_t *completion) {
	return call_complete(completion, CALL_COMPLETION_SERVER_DEAD, -EPEERDEAD, 0,
		NULL, 0);
}

bool call_completion_server_dropped(call_completion_t *completion) {
	return call_complete(completion, CALL_COMPLETION_SERVER_DROPPED, -EPEERDEAD, 0,
		NULL, 0);
}

int call_completion_read(call_completion_t *completion,
		call_completion_record_t *out_record) {
	if(!completion || !out_record) return -EINVAL;
	int32_t detail = 0;
	wait_result_t result = wait_operation_result(&completion->operation, &detail);
	if(result == WAIT_RESULT_NONE) return -EAGAIN;
	irq_flags_t flags = call_lock(completion);
	call_completion_terminal_t terminal
		= (call_completion_terminal_t)((uint32_t)detail & 0x7fffffffU);
	*out_record = (call_completion_record_t) {
		.terminal = terminal,
		.error = result == WAIT_RESULT_CONDITION ? 0
			: (int32_t)completion->status,
		.status = result == WAIT_RESULT_CONDITION ? completion->status : 0,
		.inline_length = completion->inline_length,
	};
	if(completion->inline_length)
		memcpy(out_record->inline_bytes, completion->inline_bytes,
			completion->inline_length);
	call_unlock(completion, flags);
	return 0;
}

int call_completion_deadline_arm(call_completion_t *completion,
		uint64_t deadline_ns) {
	int ret = call_completion_deadline_reserve(completion, deadline_ns);
	if(ret == 0 && !call_completion_accept_prepare(completion, 0))
		panic("call completion: new deadline already expired");
	if(ret == 0) call_completion_accept(completion);
	return ret;
}

bool call_completion_accept_prepare(call_completion_t *completion,
		uint64_t now_ns) {
	return completion && (!completion->deadline_reserved
		|| deadline_accept(&completion->deadline,
			completion->deadline_generation, now_ns));
}

int call_completion_deadline_reserve(call_completion_t *completion,
		uint64_t deadline_ns) {
	if(!completion || deadline_ns == UINT64_MAX) return -EINVAL;
	irq_flags_t flags = call_lock(completion);
	if(completion->deadline_reserved) {
		call_unlock(completion, flags);
		return -EALREADY;
	}
	completion->deadline_reserved = true;
	call_unlock(completion, flags);
	int ret = resource_account_charge(completion->operation.account,
		RESOURCE_DEADLINES, 1);
	if(ret != 0) goto rollback_reservation;
	completion->deadline_charged = true;
	completion->deadline_generation = 1;
	bool participant_attached = false;
	ret = wait_operation_participant_attach(&completion->operation,
		&completion->deadline_participant, call_deadline_detach);
	participant_attached = ret == 0;
	if(ret == 0) ret = deadline_reserve(&completion->deadline, deadline_ns,
		completion->deadline_generation, call_deadline_expire, completion);
	if(ret != 0) {
		if(participant_attached)
			(void)wait_operation_participant_settle(
				&completion->deadline_participant);
		if(resource_account_debit(completion->operation.account,
				RESOURCE_DEADLINES, 1) != 0)
			panic("call completion: deadline rollback mismatch");
		completion->deadline_charged = false;
		completion->deadline_generation = 0;
		goto rollback_reservation;
	}
	return ret;

rollback_reservation:
	flags = call_lock(completion);
	completion->deadline_reserved = false;
	call_unlock(completion, flags);
	return ret;
}

void call_completion_accept(call_completion_t *completion) {
	if(!completion) panic("call completion: invalid acceptance");
	if(completion->deadline_reserved)
		(void)deadline_try_activate(&completion->deadline,
			completion->deadline_generation);
}

int call_completion_server_binding_prepare(call_completion_t *completion,
		process_t *server) {
	if(!completion || !server) return -EINVAL;
	irq_flags_t flags = call_lock(completion);
	if(completion->server_binding_state != CALL_SERVER_BINDING_UNBOUND) {
		call_unlock(completion, flags);
		return -EALREADY;
	}
	if(wait_operation_result(&completion->operation, NULL) != WAIT_RESULT_NONE) {
		call_unlock(completion, flags);
		return -EALREADY;
	}
	completion->server_binding_state = CALL_SERVER_BINDING_PREPARED;
	completion->server_death_pending = false;
	call_unlock(completion, flags);
	int ret = lifetime_anchor_bind(&server->lifetime_anchor,
		&completion->server_subscription, &completion->object,
		call_server_death, NULL);
	if(ret != 0) {
		flags = call_lock(completion);
		if(completion->server_binding_state != CALL_SERVER_BINDING_PREPARED)
			panic("call completion: invalid failed server binding");
		completion->server_binding_state = CALL_SERVER_BINDING_UNBOUND;
		completion->server_death_pending = false;
		call_unlock(completion, flags);
		return ret;
	}
	flags = call_lock(completion);
	bool terminal = wait_operation_result(&completion->operation, NULL)
		!= WAIT_RESULT_NONE;
	call_unlock(completion, flags);
	if(terminal) {
		lifetime_subscription_unbind(&completion->server_subscription);
		flags = call_lock(completion);
		if(completion->server_binding_state != CALL_SERVER_BINDING_PREPARED)
			panic("call completion: invalid terminal server binding");
		completion->server_binding_state = CALL_SERVER_BINDING_UNBOUND;
		completion->server_death_pending = false;
		call_unlock(completion, flags);
		return -EALREADY;
	}
	return 0;
}

int call_completion_server_binding_precommit(call_completion_t *completion) {
	if(!completion) return -EINVAL;
	irq_flags_t flags = call_lock(completion);
	int ret = completion->server_binding_state != CALL_SERVER_BINDING_PREPARED
		? -ESTALE : wait_operation_result(&completion->operation, NULL)
			!= WAIT_RESULT_NONE ? -EALREADY
		: completion->server_death_pending ? -EPEERDEAD : 0;
	if(ret == 0)
		ret = wait_operation_participant_attach(&completion->operation,
			&completion->server_participant, call_server_detach);
	if(ret == 0)
		completion->server_binding_state = CALL_SERVER_BINDING_COMMITTING;
	call_unlock(completion, flags);
	return ret;
}

void call_completion_server_binding_postcommit(call_completion_t *completion) {
	if(!completion) panic("call completion: invalid server postcommit");
	irq_flags_t flags = call_lock(completion);
	if(completion->server_binding_state != CALL_SERVER_BINDING_COMMITTING)
		panic("call completion: invalid server binding postcommit");
	completion->server_binding_state = CALL_SERVER_BINDING_COMMITTED;
	bool death_pending = completion->server_death_pending;
	completion->server_death_pending = false;
	if(death_pending)
		(void)call_complete_locked(completion, CALL_COMPLETION_SERVER_DEAD,
			-EPEERDEAD, 0, NULL, 0);
	call_unlock(completion, flags);
}

void call_completion_server_binding_abort(call_completion_t *completion) {
	if(!completion) return;
	irq_flags_t flags = call_lock(completion);
	if(completion->server_binding_state == CALL_SERVER_BINDING_UNBOUND) {
		call_unlock(completion, flags);
		return;
	}
	if(completion->server_binding_state != CALL_SERVER_BINDING_PREPARED)
		panic("call completion: abort after server binding commit");
	call_unlock(completion, flags);
	lifetime_subscription_unbind(&completion->server_subscription);
	flags = call_lock(completion);
	if(completion->server_binding_state != CALL_SERVER_BINDING_PREPARED)
		panic("call completion: server binding changed during abort");
	completion->server_binding_state = CALL_SERVER_BINDING_UNBOUND;
	completion->server_death_pending = false;
	call_unlock(completion, flags);
}

bool call_completion_pending(call_completion_t *completion) {
	return completion && wait_operation_result(&completion->operation, NULL)
		== WAIT_RESULT_NONE;
}

kobject_t *call_completion_kobject(call_completion_t *completion) {
	return completion ? &completion->object : NULL;
}

call_completion_t *call_completion_from_kobject(kobject_t *object) {
	return object && object->type == KOBJECT_TYPE_CALL_COMPLETION
		? container_of(object, call_completion_t, object) : NULL;
}

capability_dependency_t *call_completion_reply_dependency(
		call_completion_t *completion) {
	return completion ? &completion->reply_dependency : NULL;
}
