#include <kernel/wait.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>

/* 本文件是 wait 模块 token 状态机的 owner：token 的绑定、取消、撤销、终结与消费。
 *
 * token 曾被设计成可挂两种后端：operation 与 registration。registration（条件注册 +
 * 五段 cleanup 位图记账）已移除 —— 它的语义位置（"条件成立导致唤醒"）被 operation 的
 * commit 覆盖（见 wait_token_finish 处的注释），且从未有生产调用者接上。
 * 现在只剩 operation 一条后端：5 个模块经 wait_token_link_operation 使用它。 */
static bool wait_result_valid(wait_result_t result) {
	return result >= WAIT_RESULT_CONDITION
		&& result <= WAIT_RESULT_THREAD_DEATH;
}

static wait_token_state_t wait_result_token_state(wait_result_t result) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return WAIT_TOKEN_COMPLETED;
		case WAIT_RESULT_TIMEOUT: return WAIT_TOKEN_TIMED_OUT;
		case WAIT_RESULT_CANCELED: return WAIT_TOKEN_CANCELED;
		case WAIT_RESULT_CLOSED: return WAIT_TOKEN_CLOSED;
		case WAIT_RESULT_REVOKED: return WAIT_TOKEN_REVOKED;
		case WAIT_RESULT_UNMAPPED: return WAIT_TOKEN_UNMAPPED;
		case WAIT_RESULT_THREAD_DEATH: return WAIT_TOKEN_THREAD_DEATH;
		default: return WAIT_TOKEN_IDLE;
	}
}

static wait_result_t wait_token_result(wait_token_state_t state) {
	switch(state) {
		case WAIT_TOKEN_COMPLETED: return WAIT_RESULT_CONDITION;
		case WAIT_TOKEN_TIMED_OUT: return WAIT_RESULT_TIMEOUT;
		case WAIT_TOKEN_CANCELED: return WAIT_RESULT_CANCELED;
		case WAIT_TOKEN_CLOSED: return WAIT_RESULT_CLOSED;
		case WAIT_TOKEN_REVOKED: return WAIT_RESULT_REVOKED;
		case WAIT_TOKEN_UNMAPPED: return WAIT_RESULT_UNMAPPED;
		case WAIT_TOKEN_THREAD_DEATH: return WAIT_RESULT_THREAD_DEATH;
		default: return WAIT_RESULT_NONE;
	}
}

static int wait_token_terminal_error(wait_token_state_t state) {
	switch(state) {
		case WAIT_TOKEN_CANCELED: return -ECANCELED;
		case WAIT_TOKEN_TIMED_OUT: return -ETIMEDOUT;
		case WAIT_TOKEN_CLOSED: return -EOBJCLOSED;
		case WAIT_TOKEN_REVOKED: return -EKEYREVOKED;
		case WAIT_TOKEN_UNMAPPED: return -EFAULT;
		case WAIT_TOKEN_THREAD_DEATH: return -ECANCELED;
		default: return -EALREADY;
	}
}

static void wait_token_propagate(wait_token_t *token,
		wait_token_state_t state) {
	atomic_fetch_add(&token->operation_readers, 1, ATOMIC_ACQUIRE);
	wait_operation_t *operation = (wait_operation_t *)atomic_load(
		&token->operation, ATOMIC_ACQUIRE);
	if(operation && wait_operation_complete(operation, wait_token_result(state), 0))
		(void)sched_wait_operation_wake(operation);
	atomic_sub_fetch(&token->operation_readers, 1, ATOMIC_RELEASE);
}

void wait_token_init(wait_token_t *token) {
	atomic_store(&token->link_claim, 0, ATOMIC_RELAXED);
	atomic_store(&token->link_readers, 0, ATOMIC_RELAXED);
	atomic_store(&token->wake, 0, ATOMIC_RELAXED);
	atomic_store(&token->wake_context, 0, ATOMIC_RELAXED);
	atomic_store(&token->release_context, 0, ATOMIC_RELAXED);
	atomic_store(&token->operation, 0, ATOMIC_RELAXED);
	atomic_store(&token->operation_claim, 0, ATOMIC_RELAXED);
	atomic_store(&token->operation_readers, 0, ATOMIC_RELAXED);
	atomic_store(&token->operation_release_pending, 0, ATOMIC_RELAXED);
	atomic_store(&token->state, WAIT_TOKEN_IDLE, ATOMIC_RELEASE);
}

int wait_token_bind(wait_token_t *token) {
	if(!token) return -EINVAL;
	uint32_t expected = WAIT_TOKEN_IDLE;
	if(atomic_compare_exchange_strong(&token->state, &expected,
			WAIT_TOKEN_BOUND, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return 0;
	return wait_token_terminal_error((wait_token_state_t)expected);
}

int wait_token_cancel(wait_token_t *token) {
	if(!token) return -EINVAL;
	uint32_t state = atomic_load(&token->state, ATOMIC_ACQUIRE);
	for(;;) {
		if(state != WAIT_TOKEN_IDLE && state != WAIT_TOKEN_BOUND)
			return -EALREADY;
		if(atomic_compare_exchange_weak(&token->state, &state,
				WAIT_TOKEN_CANCELED, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
			wait_token_propagate(token, WAIT_TOKEN_CANCELED);
			return 0;
		}
	}
}

int wait_token_revoke(wait_token_t *token) {
	if(!token) return -EINVAL;
	uint32_t state = atomic_load(&token->state, ATOMIC_ACQUIRE);
	for(;;) {
		if(state != WAIT_TOKEN_IDLE && state != WAIT_TOKEN_BOUND)
			return -EALREADY;
		if(atomic_compare_exchange_weak(&token->state, &state,
				WAIT_TOKEN_REVOKED, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
			wait_token_propagate(token, WAIT_TOKEN_REVOKED);
			return 0;
		}
	}
}

bool wait_token_finish(wait_token_t *token, wait_result_t result) {
	if(!token || !wait_result_valid(result)) return false;
	uint32_t expected = WAIT_TOKEN_BOUND;
	wait_token_state_t terminal = wait_result_token_state(result);
	if(!atomic_compare_exchange_strong(&token->state, &expected, terminal,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return false;
	wait_token_propagate(token, terminal);
	return true;
}

wait_token_state_t wait_token_state(const wait_token_t *token) {
	return (wait_token_state_t)atomic_load(&token->state, ATOMIC_ACQUIRE);
}

bool wait_token_consume(wait_token_t *token) {
	if(!token) return false;
	if(atomic_load(&token->link_claim, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&token->link_readers, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&token->operation, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&token->operation_claim, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&token->operation_readers, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&token->operation_release_pending,
				ATOMIC_ACQUIRE) != 0)
		return false;
	uint32_t state = atomic_load(&token->state, ATOMIC_ACQUIRE);
	for(;;) {
		if(state < WAIT_TOKEN_COMPLETED || state > WAIT_TOKEN_THREAD_DEATH)
			return false;
		if(atomic_compare_exchange_weak(&token->state, &state,
				WAIT_TOKEN_CONSUMED, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
			return true;
	}
}

int wait_token_link_operation(wait_token_t *token,
		wait_operation_t *operation) {
	if(!token || !operation) return -EINVAL;
	wait_token_state_t state = wait_token_state(token);
	if(state != WAIT_TOKEN_BOUND) return wait_token_terminal_error(state);
	uint32_t unclaimed = 0;
	if(!atomic_compare_exchange_strong(&token->operation_claim, &unclaimed, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) return -EBUSY;
	if(atomic_load(&token->operation_release_pending, ATOMIC_ACQUIRE) != 0) {
		atomic_store(&token->operation_claim, 0, ATOMIC_RELEASE);
		return -EBUSY;
	}
	if(!wait_operation_get(operation)) {
		atomic_store(&token->operation_claim, 0, ATOMIC_RELEASE);
		return -EOBJCLOSED;
	}
	uintptr_t expected = 0;
	if(!atomic_compare_exchange_strong(&token->operation, &expected,
			(uintptr_t)operation, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
		wait_operation_put(operation);
		atomic_store(&token->operation_claim, 0, ATOMIC_RELEASE);
		return -EBUSY;
	}
	state = wait_token_state(token);
	atomic_store(&token->operation_claim, 0, ATOMIC_RELEASE);
	if(state != WAIT_TOKEN_BOUND) wait_token_propagate(token, state);
	return 0;
}

bool wait_token_unlink_operation(wait_token_t *token,
		wait_operation_t *operation) {
	if(!token || !operation) return false;
	uint32_t unclaimed = 0;
	if(!atomic_compare_exchange_strong(&token->operation_claim, &unclaimed, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) return false;
	uintptr_t expected = (uintptr_t)operation;
	if(atomic_compare_exchange_strong(&token->operation, &expected, 0,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		atomic_store(&token->operation_release_pending, (uintptr_t)operation,
			ATOMIC_RELEASE);
	uintptr_t pending = atomic_load(&token->operation_release_pending,
		ATOMIC_ACQUIRE);
	if(atomic_load(&token->operation, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&token->operation_readers, ATOMIC_ACQUIRE) != 0
			|| pending != (uintptr_t)operation) {
		atomic_store(&token->operation_claim, 0, ATOMIC_RELEASE);
		return false;
	}
	atomic_store(&token->operation_release_pending, 0, ATOMIC_RELEASE);
	wait_operation_put(operation);
	atomic_store(&token->operation_claim, 0, ATOMIC_RELEASE);
	return true;
}
