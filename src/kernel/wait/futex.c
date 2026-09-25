#include <kernel/futex.h>

#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>
#include <kernel/wait_token_capability.h>

#include <mm/vmem.h>
#include <mm/memory_object.h>

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/lock.h>
#include <utils/memutils.h>

typedef struct futex_bucket {
	ranked_spinlock_t lock;
	list_node_t waiters;
	uint32_t waiter_count;
} futex_bucket_t;

typedef struct futex_wait_operation {
	wait_operation_t operation;
	list_node_t bucket_node;
	list_node_t range_node;
	list_node_t batch_node;
	wait_operation_participant_t source_participant;
	wait_operation_participant_t deadline_participant;
	wait_operation_participant_t token_participant;
	futex_bucket_t *bucket;
	address_space_t *address_space;
	wait_token_object_t *token;
	deadline_node_t deadline;
	uint64_t identity;
	uintptr_t address;
	uint32_t expected;
	uint64_t deadline_generation;
	volatile uint32_t bucket_attached;
	volatile uint32_t range_attached;
	bool address_space_reserved;
	bool deadline_charged;
	bool futex_charged;
} futex_wait_operation_t;

static futex_bucket_t futex_buckets[FUTEX_BUCKET_COUNT];
static volatile uint32_t futex_initialized;

#ifdef ZERO_HOST_TEST
static futex_test_backend_t test_backend;

void futex_set_test_backend(const futex_test_backend_t *backend) {
	test_backend = backend ? *backend : (futex_test_backend_t){0};
}
#endif

static uint32_t futex_hash(uint64_t identity, uintptr_t address) {
	uint64_t value = identity ^ ((uint64_t)address >> 2);
	value ^= value >> 33;
	value *= 0xff51afd7ed558ccdULL;
	value ^= value >> 33;
	return (uint32_t)value & (FUTEX_BUCKET_COUNT - 1);
}

#ifdef ZERO_HOST_TEST
uint32_t futex_test_hash(uint64_t identity, uintptr_t address) {
	return futex_hash(identity, address);
}

bool futex_test_key_equal(uint64_t first_identity, uintptr_t first_address,
		uint64_t second_identity, uintptr_t second_address) {
	return first_identity == second_identity
		&& first_address == second_address;
}
#endif

void futex_init(void) {
	uint32_t expected = 0;
	if(!atomic_compare_exchange_strong(&futex_initialized, &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return;
	for(uint32_t i = 0; i < FUTEX_BUCKET_COUNT; i++) {
		ranked_spinlock_init(&futex_buckets[i].lock, LOCK_RANK_WAIT_QUEUE,
			"futex.bucket");
		list_init(&futex_buckets[i].waiters);
	}
}

static int futex_validate_address(uintptr_t address) {
	if(address & (sizeof(uint32_t) - 1)) return -EINVAL;
	return address_space_user_range_allowed(address, sizeof(uint32_t))
		? 0 : -EFAULT;
}

static int futex_load_locked(address_space_t *address_space, uintptr_t address,
		uint32_t *out_value) {
#ifdef ZERO_HOST_TEST
	if(test_backend.load) return test_backend.load(address_space, address,
		out_value);
#endif
	if(!paging_user_is_accessible(address_space->pgd, address, USER_ACCESS_READ))
		return -EFAULT;
	uintptr_t paddr;
	if(paging_translate(address_space->pgd, address, &paddr) != 0)
		return -EFAULT;
	const volatile uint32_t *word = (const volatile uint32_t *)vmem_higher_half(
		paddr);
	*out_value = atomic_load(word, ATOMIC_ACQUIRE);
	return 0;
}

static bool futex_key_matches(const futex_wait_operation_t *wait,
		uint64_t identity, uintptr_t address) {
	return wait->identity == identity && wait->address == address;
}

static void futex_detach_bucket(futex_wait_operation_t *wait) {
	irq_flags_t flags = ranked_spinlock_acquire(&wait->bucket->lock);
	if(atomic_load(&wait->bucket_attached, ATOMIC_RELAXED)) {
		list_remove(&wait->bucket_node);
		atomic_store(&wait->bucket_attached, 0, ATOMIC_RELEASE);
		wait->bucket->waiter_count--;
	}
	ranked_spinlock_release(&wait->bucket->lock, flags);
}

static void futex_detach_range(futex_wait_operation_t *wait) {
	irq_flags_t flags = ranked_spinlock_acquire(
		&wait->address_space->futex_range_lock);
	if(atomic_load(&wait->range_attached, ATOMIC_RELAXED)) {
		list_remove(&wait->range_node);
		atomic_store(&wait->range_attached, 0, ATOMIC_RELEASE);
		wait->address_space->futex_waiter_count--;
	}
	ranked_spinlock_release(&wait->address_space->futex_range_lock, flags);
}

static void futex_source_detach(wait_operation_participant_t *participant) {
	futex_wait_operation_t *wait = container_of(participant,
		futex_wait_operation_t, source_participant);
	futex_detach_bucket(wait);
	futex_detach_range(wait);
	if(!atomic_load(&wait->bucket_attached, ATOMIC_ACQUIRE)
			&& !atomic_load(&wait->range_attached, ATOMIC_ACQUIRE))
		(void)wait_operation_participant_settle(participant);
}

static void futex_deadline_detach(wait_operation_participant_t *participant) {
	futex_wait_operation_t *wait = container_of(participant,
		futex_wait_operation_t, deadline_participant);
	if(deadline_try_detach(&wait->deadline, wait->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void futex_token_detach(wait_operation_participant_t *participant) {
	futex_wait_operation_t *wait = container_of(participant,
		futex_wait_operation_t, token_participant);
	if(wait_token_unlink_operation(&wait->token->token, &wait->operation))
		(void)wait_operation_participant_settle(participant);
}

static void futex_operation_release(wait_operation_t *operation) {
	futex_wait_operation_t *wait = container_of(operation,
		futex_wait_operation_t, operation);
	if(wait->deadline_charged) {
		if(resource_account_debit(operation->account, RESOURCE_DEADLINES, 1) != 0)
			panic("futex: deadline charge mismatch");
		wait->deadline_charged = false;
	}
	if(wait->futex_charged) {
		if(resource_account_debit(operation->account,
				RESOURCE_FUTEX_REGISTRATIONS, 1) != 0)
			panic("futex: registration charge mismatch");
		wait->futex_charged = false;
	}
	if(wait->token) wait_token_object_put(wait->token);
	if(wait->address_space_reserved)
		address_space_release_active(wait->address_space);
}

static void futex_deadline_expire(void *context, uint64_t generation) {
	futex_wait_operation_t *wait = context;
	if(wait->deadline_generation == generation
			&& wait_operation_complete(&wait->operation, WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(&wait->operation);
}

static int futex_operation_create(process_t *process, uintptr_t address,
		uint32_t expected, uint64_t deadline_ns, wait_token_object_t *token,
		futex_wait_operation_t **out_wait) {
	*out_wait = NULL;
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(process->resource_account,
		sizeof(futex_wait_operation_t), futex_operation_release, &base);
	if(ret != 0) return ret;
	futex_wait_operation_t *wait = container_of(base,
		futex_wait_operation_t, operation);
	list_init(&wait->bucket_node);
	list_init(&wait->range_node);
	list_init(&wait->batch_node);
	deadline_node_init(&wait->deadline);
	wait->address_space = &process->address_space;
	wait->identity = process->address_space.identity;
	wait->address = address;
	wait->expected = expected;
	wait->token = token;
	wait->bucket = &futex_buckets[futex_hash(wait->identity, address)];
	if(!address_space_try_reserve_operation(wait->address_space)) {
		ret = -EOBJCLOSED;
		goto fail;
	}
	wait->address_space_reserved = true;
	ret = resource_account_charge(base->account, RESOURCE_FUTEX_REGISTRATIONS, 1);
	if(ret != 0) goto fail;
	wait->futex_charged = true;
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(base->account, RESOURCE_DEADLINES, 1);
		if(ret != 0) goto fail;
		wait->deadline_charged = true;
	}
	ret = sched_wait_operation_install_current(base);
	if(ret != 0) goto fail;
	ret = wait_operation_participant_attach(base, &wait->source_participant,
		futex_source_detach);
	if(ret != 0) goto abandon;
	*out_wait = wait;
	return 0;

abandon:
	(void)sched_wait_operation_abandon(base);
fail:
	wait_operation_put(base);
	return ret;
}

static int futex_publish(futex_wait_operation_t *wait, uint64_t deadline_ns) {
	address_space_t *address_space = wait->address_space;
	futex_bucket_t *bucket = wait->bucket;
	irq_flags_t bucket_flags = ranked_spinlock_acquire(&bucket->lock);
	irq_flags_t page_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	irq_flags_t range_flags = ranked_spinlock_acquire(
		&address_space->futex_range_lock);
	int ret = 0;
	uint32_t value = 0;
	if(address_space_state_load(address_space) != ADDRESS_SPACE_ACTIVE)
		ret = -EFAULT;
	else if(bucket->waiter_count >= FUTEX_BUCKET_MAX_WAITERS
			|| address_space->futex_waiter_count
				>= FUTEX_ADDRESS_SPACE_MAX_WAITERS)
		ret = -ENOSPC;
	else if((ret = futex_load_locked(address_space, wait->address,
			&value)) == 0 && value != wait->expected)
		ret = -EAGAIN;
	if(ret == 0) {
		list_append(&bucket->waiters, &wait->bucket_node);
		bucket->waiter_count++;
		atomic_store(&wait->bucket_attached, 1, ATOMIC_RELEASE);
		list_append(&address_space->futex_waiters, &wait->range_node);
		address_space->futex_waiter_count++;
		atomic_store(&wait->range_attached, 1, ATOMIC_RELEASE);
	}
	ranked_spinlock_release(&address_space->futex_range_lock, range_flags);
	ranked_spinlock_release(&address_space->page_table_lock, page_flags);
	if(ret == 0 && wait->token) {
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->token_participant, futex_token_detach);
		if(ret == 0) {
			ret = wait_token_link_operation(&wait->token->token, &wait->operation);
			if(ret != 0)
				(void)wait_operation_participant_settle(&wait->token_participant);
		}
		if(ret != 0)
			(void)wait_operation_complete(&wait->operation,
				WAIT_RESULT_CANCELED, 0);
	}
	if(ret == 0 && deadline_ns != UINT64_MAX) {
		if(clocksource_ns() >= deadline_ns) {
			(void)wait_operation_complete(&wait->operation, WAIT_RESULT_TIMEOUT, 0);
		} else {
			wait->deadline_generation = 1;
			ret = wait_operation_participant_attach(&wait->operation,
				&wait->deadline_participant, futex_deadline_detach);
			if(ret == 0) ret = deadline_attach(&wait->deadline, deadline_ns,
				wait->deadline_generation, futex_deadline_expire, wait);
			if(ret != 0) {
				(void)wait_operation_participant_settle(
					&wait->deadline_participant);
				(void)wait_operation_complete(&wait->operation,
					WAIT_RESULT_CANCELED, 0);
			}
		}
	}
	ranked_spinlock_release(&bucket->lock, bucket_flags);
	return ret;
}

static int futex_wait_result_error(wait_result_t result) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_CANCELED:
		case WAIT_RESULT_THREAD_DEATH: return -ECANCELED;
		case WAIT_RESULT_UNMAPPED: return -EFAULT;
		case WAIT_RESULT_CLOSED: return -EOBJCLOSED;
		case WAIT_RESULT_REVOKED: return -EKEYREVOKED;
		default: return -ECANCELED;
	}
}

static void futex_finish_token(wait_token_object_t *token, int ret) {
	if(!token) return;
	wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
		: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
		: ret == -ECANCELED ? WAIT_RESULT_CANCELED
		: ret == -EFAULT ? WAIT_RESULT_UNMAPPED : WAIT_RESULT_CANCELED;
	(void)wait_token_object_finish(token, result);
}

int64_t futex_wait_syscall(process_t *process, uintptr_t user_address,
		uint64_t expected, uint64_t flags, uint64_t deadline_ns,
		uint64_t token_handle, uint64_t reserved) {
	if(!process || flags != 0 || reserved != 0 || expected > UINT32_MAX)
		return -EINVAL;
	int ret = futex_validate_address(user_address);
	if(ret != 0) return ret;
	futex_init();
	wait_token_object_t *token = NULL;
	if(token_handle != 0) {
		ret = wait_token_capability_bind(process, token_handle, &token);
		if(ret != 0) return ret;
	}
	futex_wait_operation_t *wait = NULL;
	ret = futex_operation_create(process, user_address, (uint32_t)expected,
		deadline_ns, token, &wait);
	if(ret != 0) {
		if(token) wait_token_object_put(token);
		return ret;
	}
	/* Ownership of the capability reference moved into the operation. */
	token = NULL;
	ret = futex_publish(wait, deadline_ns);
	if(!atomic_load(&wait->range_attached, ATOMIC_ACQUIRE)) {
		(void)sched_wait_operation_abandon(&wait->operation);
		wait_operation_put(&wait->operation);
		return ret;
	}
	if(sched_wait_operation_block_current(&wait->operation)) sched_yield();
	wait_result_t result = sched_wait_operation_finish_current(&wait->operation,
		NULL);
	ret = futex_wait_result_error(result);
	futex_finish_token(wait->token, ret);
	sched_wait_operation_frame_complete(&wait->operation);
	return ret;
}

int64_t futex_wake_syscall(process_t *process, uintptr_t user_address,
		uint64_t maximum_count, uint64_t flags) {
	if(!process || flags != 0 || maximum_count > UINT32_MAX) return -EINVAL;
	int ret = futex_validate_address(user_address);
	if(ret != 0) return ret;
	futex_init();
	uint64_t identity = process->address_space.identity;
	futex_bucket_t *bucket = &futex_buckets[futex_hash(identity, user_address)];
	futex_wait_operation_t *winners[FUTEX_BUCKET_MAX_WAITERS];
	uint32_t winner_count = 0;
	irq_flags_t bucket_flags = ranked_spinlock_acquire(&bucket->lock);
	irq_flags_t page_flags = ranked_spinlock_acquire(
		&process->address_space.page_table_lock);
	uint32_t ignored;
	ret = futex_load_locked(&process->address_space, user_address, &ignored);
	ranked_spinlock_release(&process->address_space.page_table_lock, page_flags);
	if(ret == 0 && maximum_count != 0) {
		list_node_t *node = bucket->waiters.next;
		while(node != &bucket->waiters && winner_count < maximum_count) {
			futex_wait_operation_t *wait = container_of(node,
				futex_wait_operation_t, bucket_node);
			node = node->next;
			if(!futex_key_matches(wait, identity, user_address)) continue;
			if(!wait_operation_complete(&wait->operation,
					WAIT_RESULT_CONDITION, 0))
				continue;
			list_remove(&wait->bucket_node);
			atomic_store(&wait->bucket_attached, 0, ATOMIC_RELEASE);
			bucket->waiter_count--;
			if(!wait_operation_get(&wait->operation))
				panic("futex: winner lost operation reference");
			winners[winner_count++] = wait;
		}
	}
	ranked_spinlock_release(&bucket->lock, bucket_flags);
	for(uint32_t i = 0; i < winner_count; i++) {
#ifdef ZERO_HOST_TEST
		if(test_backend.wake)
			test_backend.wake(winners[i], WAIT_RESULT_CONDITION);
		else
#endif
			(void)sched_wait_operation_wake(&winners[i]->operation);
		wait_operation_put(&winners[i]->operation);
	}
	return ret == 0 ? (int64_t)winner_count : ret;
}

void futex_invalidation_batch_init(futex_invalidation_batch_t *batch) {
	if(batch) list_init(&batch->waiters);
}

void futex_address_space_invalidate_locked(address_space_t *address_space,
		uintptr_t start, size_t size, wait_result_t result,
		futex_invalidation_batch_t *batch) {
	if(!address_space || !batch || size == 0) return;
	uintptr_t end = start + size;
	if(end < start) end = UINTPTR_MAX;
	irq_flags_t flags = ranked_spinlock_acquire(
		&address_space->futex_range_lock);
	list_node_t *node = address_space->futex_waiters.next;
	while(node != &address_space->futex_waiters) {
		futex_wait_operation_t *wait = container_of(node,
			futex_wait_operation_t, range_node);
		node = node->next;
		if(wait->address < start || wait->address >= end) continue;
		if(!wait_operation_complete(&wait->operation, result, 0)) continue;
		list_remove(&wait->range_node);
		atomic_store(&wait->range_attached, 0, ATOMIC_RELEASE);
		address_space->futex_waiter_count--;
		if(!wait_operation_get(&wait->operation))
			panic("futex: invalidation lost operation reference");
		list_append(&batch->waiters, &wait->batch_node);
	}
	ranked_spinlock_release(&address_space->futex_range_lock, flags);
}

void futex_invalidation_complete(futex_invalidation_batch_t *batch) {
	if(!batch) return;
	list_node_t *node;
	while((node = list_pop(&batch->waiters)) != NULL) {
		futex_wait_operation_t *wait = container_of(node,
			futex_wait_operation_t, batch_node);
		futex_detach_bucket(wait);
		if(!atomic_load(&wait->bucket_attached, ATOMIC_ACQUIRE)
				&& !atomic_load(&wait->range_attached, ATOMIC_ACQUIRE))
			(void)wait_operation_participant_settle(&wait->source_participant);
		(void)sched_wait_operation_wake(&wait->operation);
		wait_operation_put(&wait->operation);
	}
}
