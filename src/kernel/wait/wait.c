#include <kernel/wait.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>

/* 本文件是wait模块内部状态机（`wait_registration_*`）的唯一owner。
 * 这些入口的声明刻意不放在公共头里（只在`ZERO_HOST_TEST`下对测试可见），
 * 因此生产编译时由本文件自己持有前置声明。
 * 注意：这条状态机在生产路径上不可达 —— 入口`wait_registration_prepare`/`arm`零生产调用，
 * 且`token->registration`的唯一写入者`wait_token_link_registration`同样零生产调用。 */
void wait_registration_init(wait_registration_t *registration);
int wait_registration_prepare(wait_registration_t *registration,
	uint64_t *out_generation);
bool wait_registration_abort_prepare(wait_registration_t *registration,
	uint64_t generation);
bool wait_registration_arm(wait_registration_t *registration,
	uint64_t generation, wait_token_t *token);
bool wait_registration_win(wait_registration_t *registration,
	uint64_t generation, wait_result_t result);
wait_registration_state_t wait_registration_state(
	const wait_registration_t *registration);
wait_result_t wait_registration_result(
	const wait_registration_t *registration, uint64_t generation);
bool wait_registration_begin_cleanup(wait_registration_t *registration,
	uint64_t generation);
uint32_t wait_registration_claim_cleanup(wait_registration_t *registration,
	uint64_t generation, uint32_t bits);
bool wait_registration_require_cleanup(wait_registration_t *registration,
	uint64_t generation, uint32_t bits);
bool wait_registration_complete_cleanup(wait_registration_t *registration,
	uint64_t generation, uint32_t bits);
uint32_t wait_registration_run_cleanup(wait_registration_t *registration,
	uint64_t generation, uint32_t bits, wait_cleanup_t cleanup, void *context);
bool wait_registration_consume(wait_registration_t *registration,
	uint64_t generation);

#define WAIT_STATE_BITS 8
#define WAIT_STATE_MASK ((1U << WAIT_STATE_BITS) - 1)
#define WAIT_RESULT_BITS 8
#define WAIT_GENERATION_SHIFT (WAIT_STATE_BITS + WAIT_RESULT_BITS)
#define WAIT_LOW_MASK ((1ULL << WAIT_GENERATION_SHIFT) - 1)

static uint32_t wait_state_result(wait_registration_state_t state,
	wait_result_t result) {
	return (uint32_t)state | ((uint32_t)result << WAIT_STATE_BITS);
}

static wait_registration_state_t wait_unpack_state(uint32_t value) {
	return (wait_registration_state_t)(value & WAIT_STATE_MASK);
}

static wait_result_t wait_unpack_result(uint32_t value) {
	return (wait_result_t)(value >> WAIT_STATE_BITS);
}

static uint64_t wait_generation_state(uint64_t generation,
		wait_registration_state_t state, wait_result_t result) {
	return (generation << WAIT_GENERATION_SHIFT)
		| wait_state_result(state, result);
}

static uint64_t wait_unpack_generation(uint64_t value) {
	return value >> WAIT_GENERATION_SHIFT;
}

static uint32_t wait_unpack_state_result(uint64_t value) {
	return (uint32_t)(value & WAIT_LOW_MASK);
}

static bool wait_result_valid(wait_result_t result) {
	return result >= WAIT_RESULT_CONDITION
		&& result <= WAIT_RESULT_THREAD_DEATH;
}

static wait_registration_state_t wait_result_registration_state(
	wait_result_t result) {
	return (wait_registration_state_t)(WAIT_REGISTRATION_WON_CONDITION
		+ result - WAIT_RESULT_CONDITION);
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
		case WAIT_TOKEN_CLOSED: return -EPIPE;
		case WAIT_TOKEN_REVOKED: return -EKEYREVOKED;
		case WAIT_TOKEN_UNMAPPED: return -EFAULT;
		case WAIT_TOKEN_THREAD_DEATH: return -ECANCELED;
		default: return -EALREADY;
	}
}

static void wait_token_propagate(wait_token_t *token,
		wait_token_state_t state) {
	atomic_fetch_add(&token->link_readers, 1, ATOMIC_ACQUIRE);
	wait_registration_t *registration = (wait_registration_t *)atomic_load(
		&token->registration, ATOMIC_ACQUIRE);
	uint64_t generation = atomic_load(&token->registration_generation,
		ATOMIC_ACQUIRE);
	if(registration && wait_registration_win(registration, generation,
			wait_token_result(state))) {
		wait_token_wake_t wake = (wait_token_wake_t)atomic_load(&token->wake,
			ATOMIC_ACQUIRE);
		void *context = (void *)atomic_load(&token->wake_context, ATOMIC_ACQUIRE);
		if(wake) wake(context, generation);
	}
	atomic_sub_fetch(&token->link_readers, 1, ATOMIC_RELEASE);
	atomic_fetch_add(&token->operation_readers, 1, ATOMIC_ACQUIRE);
	wait_operation_t *operation = (wait_operation_t *)atomic_load(
		&token->operation, ATOMIC_ACQUIRE);
	if(operation && wait_operation_complete(operation, wait_token_result(state), 0))
		(void)sched_wait_operation_wake(operation);
	atomic_sub_fetch(&token->operation_readers, 1, ATOMIC_RELEASE);
}

void wait_registration_init(wait_registration_t *registration) {
	registration->cleanup_lock = (irq_spinlock_t){0};
	registration->cleanup_required = 0;
	registration->cleanup_claimed = 0;
	registration->cleanup_completed = 0;
	atomic_store(&registration->generation_state,
		wait_generation_state(0, WAIT_REGISTRATION_IDLE, WAIT_RESULT_NONE),
		ATOMIC_RELEASE);
}

static irq_flags_t wait_cleanup_lock(wait_registration_t *registration) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&registration->cleanup_lock);
	return 0;
#else
	return irq_spinlock_acquire(&registration->cleanup_lock);
#endif
}

static void wait_cleanup_unlock(wait_registration_t *registration,
		irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&registration->cleanup_lock);
#else
	irq_spinlock_release(&registration->cleanup_lock, flags);
#endif
}

int wait_registration_prepare(wait_registration_t *registration,
		uint64_t *out_generation) {
	if(!registration || !out_generation) return -EINVAL;
	irq_flags_t flags = wait_cleanup_lock(registration);
	uint64_t current = atomic_load(&registration->generation_state,
		ATOMIC_ACQUIRE);
	wait_registration_state_t state = wait_unpack_state(
		wait_unpack_state_result(current));
	if(state != WAIT_REGISTRATION_IDLE
			&& state != WAIT_REGISTRATION_CONSUMED) {
		wait_cleanup_unlock(registration, flags);
		return -EBUSY;
	}
	uint64_t generation = wait_unpack_generation(current);
	if(generation == WAIT_REGISTRATION_GENERATION_MAX) {
		wait_cleanup_unlock(registration, flags);
		return -EOVERFLOW;
	}
	uint64_t preparing = wait_generation_state(generation + 1,
		WAIT_REGISTRATION_PREPARING, WAIT_RESULT_NONE);
	if(!atomic_compare_exchange_strong(&registration->generation_state, &current,
			preparing, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
		wait_cleanup_unlock(registration, flags);
		return -EBUSY;
	}
	generation++;
	registration->cleanup_required = WAIT_CLEANUP_SCHEDULER;
	registration->cleanup_claimed = 0;
	registration->cleanup_completed = 0;
	*out_generation = generation;
	wait_cleanup_unlock(registration, flags);
	return 0;
}

bool wait_registration_abort_prepare(wait_registration_t *registration,
		uint64_t generation) {
	if(!registration || generation == 0) return false;
	uint64_t expected = wait_generation_state(generation,
		WAIT_REGISTRATION_PREPARING, WAIT_RESULT_NONE);
	return atomic_compare_exchange_strong(&registration->generation_state,
		&expected, wait_generation_state(generation,
			WAIT_REGISTRATION_CONSUMED, WAIT_RESULT_NONE),
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE);
}

bool wait_registration_arm(wait_registration_t *registration,
		uint64_t generation, wait_token_t *token) {
	if(!registration || generation == 0) return false;
	uint64_t expected = wait_generation_state(generation,
		WAIT_REGISTRATION_PREPARING, WAIT_RESULT_NONE);
	if(!atomic_compare_exchange_strong(&registration->generation_state, &expected,
			wait_generation_state(generation, WAIT_REGISTRATION_ARMED,
				WAIT_RESULT_NONE),
			ATOMIC_RELEASE, ATOMIC_ACQUIRE))
		return false;
	if(token) {
		wait_result_t result = wait_token_result(wait_token_state(token));
		if(result != WAIT_RESULT_NONE)
			wait_registration_win(registration, generation, result);
	}
	return true;
}

bool wait_registration_win(wait_registration_t *registration,
	uint64_t generation, wait_result_t result) {
	if(!registration || generation == 0 || !wait_result_valid(result))
		return false;
	uint64_t expected = wait_generation_state(generation,
		WAIT_REGISTRATION_ARMED, WAIT_RESULT_NONE);
	return atomic_compare_exchange_strong(&registration->generation_state,
		&expected, wait_generation_state(generation,
			wait_result_registration_state(result), result),
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE);
}

wait_registration_state_t wait_registration_state(
	const wait_registration_t *registration) {
	return wait_unpack_state(wait_unpack_state_result(atomic_load(
		&registration->generation_state, ATOMIC_ACQUIRE)));
}

wait_result_t wait_registration_result(
	const wait_registration_t *registration, uint64_t generation) {
	if(!registration || generation == 0) return WAIT_RESULT_NONE;
	uint64_t current = atomic_load(&registration->generation_state,
		ATOMIC_ACQUIRE);
	if(wait_unpack_generation(current) != generation) return WAIT_RESULT_NONE;
	return wait_unpack_result(wait_unpack_state_result(current));
}

bool wait_registration_begin_cleanup(wait_registration_t *registration,
	uint64_t generation) {
	if(!registration || generation == 0) return false;
	uint64_t current = atomic_load(&registration->generation_state,
		ATOMIC_ACQUIRE);
	for(;;) {
		if(wait_unpack_generation(current) != generation) return false;
		uint32_t state_result = wait_unpack_state_result(current);
		wait_registration_state_t state = wait_unpack_state(state_result);
		if(state < WAIT_REGISTRATION_WON_CONDITION
				|| state > WAIT_REGISTRATION_WON_THREAD_DEATH)
			return false;
		uint64_t cleaning = wait_generation_state(generation,
			WAIT_REGISTRATION_CLEANING, wait_unpack_result(state_result));
		if(atomic_compare_exchange_weak(&registration->generation_state, &current,
				cleaning, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
			return true;
	}
}

uint32_t wait_registration_claim_cleanup(wait_registration_t *registration,
		uint64_t generation, uint32_t bits) {
	if(!registration || generation == 0 || bits == 0)
		return 0;
	irq_flags_t flags = wait_cleanup_lock(registration);
	uint64_t current = atomic_load(&registration->generation_state,
		ATOMIC_ACQUIRE);
	if(wait_unpack_generation(current) != generation
			|| wait_unpack_state(wait_unpack_state_result(current))
				!= WAIT_REGISTRATION_CLEANING) {
		wait_cleanup_unlock(registration, flags);
		return 0;
	}
	uint32_t claimed = bits & registration->cleanup_required
		& ~registration->cleanup_claimed;
	registration->cleanup_claimed |= claimed;
	wait_cleanup_unlock(registration, flags);
	return claimed;
}

bool wait_registration_require_cleanup(wait_registration_t *registration,
		uint64_t generation, uint32_t bits) {
	if(!registration || generation == 0 || bits == 0) return false;
	irq_flags_t flags = wait_cleanup_lock(registration);
	uint64_t current = atomic_load(&registration->generation_state,
		ATOMIC_ACQUIRE);
	bool valid = wait_unpack_generation(current) == generation
		&& (wait_unpack_state(wait_unpack_state_result(current))
				== WAIT_REGISTRATION_PREPARING
			|| wait_unpack_state(wait_unpack_state_result(current))
					== WAIT_REGISTRATION_ARMED);
	if(valid) registration->cleanup_required |= bits;
	wait_cleanup_unlock(registration, flags);
	return valid;
}

bool wait_registration_complete_cleanup(wait_registration_t *registration,
		uint64_t generation, uint32_t bits) {
	if(!registration || generation == 0 || bits == 0) return false;
	irq_flags_t flags = wait_cleanup_lock(registration);
	uint64_t current = atomic_load(&registration->generation_state,
		ATOMIC_ACQUIRE);
	bool valid = wait_unpack_generation(current) == generation
		&& wait_unpack_state(wait_unpack_state_result(current))
			== WAIT_REGISTRATION_CLEANING
		&& (bits & ~registration->cleanup_claimed) == 0;
	if(valid) registration->cleanup_completed |= bits;
	wait_cleanup_unlock(registration, flags);
	return valid;
}

uint32_t wait_registration_run_cleanup(wait_registration_t *registration,
		uint64_t generation, uint32_t bits, wait_cleanup_t cleanup, void *context) {
	if(!cleanup) return 0;
	uint32_t claimed = wait_registration_claim_cleanup(registration, generation,
		bits);
	if(!claimed) return 0;
	cleanup(context, generation);
	if(!wait_registration_complete_cleanup(registration, generation, claimed))
		return 0;
	return claimed;
}

bool wait_registration_consume(wait_registration_t *registration,
		uint64_t generation) {
	if(!registration || generation == 0) return false;
	irq_flags_t flags = wait_cleanup_lock(registration);
	uint64_t current = atomic_load(&registration->generation_state,
		ATOMIC_ACQUIRE);
	for(;;) {
		if(wait_unpack_generation(current) != generation) break;
		uint32_t state_result = wait_unpack_state_result(current);
		if(wait_unpack_state(state_result) != WAIT_REGISTRATION_CLEANING)
			break;
		if(registration->cleanup_completed != registration->cleanup_required)
			break;
		uint64_t consumed = wait_generation_state(generation,
			WAIT_REGISTRATION_CONSUMED, wait_unpack_result(state_result));
		if(atomic_compare_exchange_weak(&registration->generation_state, &current,
				consumed, ATOMIC_RELEASE, ATOMIC_ACQUIRE)) {
			wait_cleanup_unlock(registration, flags);
			return true;
		}
	}
	wait_cleanup_unlock(registration, flags);
	return false;
}

void wait_token_init(wait_token_t *token) {
	atomic_store(&token->link_claim, 0, ATOMIC_RELAXED);
	atomic_store(&token->link_readers, 0, ATOMIC_RELAXED);
	atomic_store(&token->registration, 0, ATOMIC_RELAXED);
	atomic_store(&token->registration_generation, 0, ATOMIC_RELAXED);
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

int wait_token_link_registration(wait_token_t *token,
		wait_registration_t *registration, uint64_t generation,
		wait_token_wake_t wake, void *wake_context,
		wait_token_retain_t retain_context, wait_token_release_t release_context) {
	if(!token || !registration || generation == 0
			|| wait_unpack_generation(atomic_load(&registration->generation_state,
				ATOMIC_ACQUIRE)) != generation
			|| (wait_registration_state(registration)
				!= WAIT_REGISTRATION_PREPARING
				&& wait_registration_state(registration)
					!= WAIT_REGISTRATION_ARMED))
		return -EINVAL;
	wait_token_state_t state = wait_token_state(token);
	if(state != WAIT_TOKEN_BOUND) return wait_token_terminal_error(state);
	if((retain_context || release_context) && (!retain_context || !release_context))
		return -EINVAL;
	if(retain_context && !retain_context(wake_context)) return -EPIPE;
	uint32_t unclaimed = 0;
	if(!atomic_compare_exchange_strong(&token->link_claim, &unclaimed, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
		if(release_context) release_context(wake_context);
		return -EBUSY;
	}
	if(atomic_load(&token->link_readers, ATOMIC_ACQUIRE) != 0) {
		atomic_store(&token->link_claim, 0, ATOMIC_RELEASE);
		if(release_context) release_context(wake_context);
		return -EBUSY;
	}
	state = wait_token_state(token);
	if(state != WAIT_TOKEN_BOUND) {
		atomic_store(&token->link_claim, 0, ATOMIC_RELEASE);
		if(release_context) release_context(wake_context);
		return wait_token_terminal_error(state);
	}
	if(atomic_load(&token->registration, ATOMIC_ACQUIRE) != 0) {
		atomic_store(&token->link_claim, 0, ATOMIC_RELEASE);
		if(release_context) release_context(wake_context);
		return -EBUSY;
	}
	if(!wait_registration_require_cleanup(registration, generation,
			WAIT_CLEANUP_TOKEN)) {
		atomic_store(&token->link_claim, 0, ATOMIC_RELEASE);
		if(release_context) release_context(wake_context);
		return -EINVAL;
	}
	atomic_store(&token->wake_context, (uintptr_t)wake_context, ATOMIC_RELEASE);
	atomic_store(&token->release_context, (uintptr_t)release_context,
		ATOMIC_RELEASE);
	atomic_store(&token->wake, (uintptr_t)wake, ATOMIC_RELEASE);
	atomic_store(&token->registration_generation, generation, ATOMIC_RELEASE);
	atomic_store(&token->registration, (uintptr_t)registration, ATOMIC_RELEASE);
	state = wait_token_state(token);
	atomic_store(&token->link_claim, 0, ATOMIC_RELEASE);
	if(state != WAIT_TOKEN_BOUND) {
		wait_token_propagate(token, state);
		return 0;
	}
	return 0;
}

bool wait_token_unlink_registration(wait_token_t *token,
	wait_registration_t *registration, uint64_t generation) {
	if(!token || !registration || generation == 0) return false;
	if(atomic_load(&token->link_claim, ATOMIC_ACQUIRE) != 0) return false;
	if(atomic_load(&token->registration_generation, ATOMIC_ACQUIRE)
			!= generation)
		return false;
	uintptr_t expected = (uintptr_t)registration;
	if(expected != 0)
		atomic_compare_exchange_strong(&token->registration, &expected, 0,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE);
	if(atomic_load(&token->registration, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&token->link_readers, ATOMIC_ACQUIRE) != 0)
		return false;
	atomic_store(&token->registration_generation, 0, ATOMIC_RELEASE);
	wait_token_release_t release = (wait_token_release_t)atomic_load(
		&token->release_context, ATOMIC_ACQUIRE);
	void *context = (void *)atomic_load(&token->wake_context, ATOMIC_ACQUIRE);
	atomic_store(&token->wake, 0, ATOMIC_RELEASE);
	atomic_store(&token->wake_context, 0, ATOMIC_RELEASE);
	atomic_store(&token->release_context, 0, ATOMIC_RELEASE);
	if(release) release(context);
	return true;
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
			|| atomic_load(&token->registration, ATOMIC_ACQUIRE) != 0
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
		return -EPIPE;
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
