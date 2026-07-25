#include <kernel/futex.h>

#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/sched.h>
#include <kernel/wait_token_capability.h>

#include <mm/vmem.h>
#include <mm/memory_object.h>

#include <utils/atomic.h>
#include <utils/debug.h>
#include <utils/lock.h>
#include <utils/memutils.h>

typedef struct futex_bucket {
	ranked_spinlock_t lock;
	list_node_t waiters;
	uint32_t waiter_count;
} futex_bucket_t;

typedef struct futex_waiter {
	list_node_t bucket_node;
	list_node_t range_node;
	list_node_t invalidation_node;
	futex_bucket_t *bucket;
	address_space_t *address_space;
	resource_account_t *account;
	thread_t *thread;
	wait_token_object_t *token;
	deadline_node_t deadline;
	uint64_t identity;
	uintptr_t address;
	uint64_t generation;
	volatile uint32_t readers;
	bool bucket_attached;
	bool range_attached;
	bool waiter_charged;
	bool deadline_charged;
	bool futex_charged;
} futex_waiter_t;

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
	return user_vaddr_range_allowed(address, sizeof(uint32_t)) ? 0 : -EFAULT;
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

static bool futex_key_matches(const futex_waiter_t *waiter, uint64_t identity,
		uintptr_t address) {
	return waiter->identity == identity && waiter->address == address;
}

static void futex_waiter_detach_bucket(futex_waiter_t *waiter) {
	futex_bucket_t *bucket = waiter->bucket;
	if(!bucket) return;
	irq_flags_t flags = ranked_spinlock_acquire(&bucket->lock);
	if(waiter->bucket_attached) {
		list_remove(&waiter->bucket_node);
		waiter->bucket_attached = false;
		bucket->waiter_count--;
	}
	ranked_spinlock_release(&bucket->lock, flags);
}

static void futex_waiter_detach_range(futex_waiter_t *waiter) {
	address_space_t *address_space = waiter->address_space;
	if(!address_space) return;
	irq_flags_t flags = ranked_spinlock_acquire(
		&address_space->futex_range_lock);
	if(waiter->range_attached) {
		list_remove(&waiter->range_node);
		waiter->range_attached = false;
		address_space->futex_waiter_count--;
	}
	ranked_spinlock_release(&address_space->futex_range_lock, flags);
}

static void futex_waiter_cleanup(void *context, uint64_t generation) {
	futex_waiter_t *waiter = context;
	if(waiter->generation != generation) return;
	futex_waiter_detach_bucket(waiter);
	futex_waiter_detach_range(waiter);
	(void)deadline_detach(&waiter->deadline, generation);
	while(atomic_load(&waiter->readers, ATOMIC_ACQUIRE) != 0)
		asm volatile("pause");
	if(waiter->deadline_charged) {
		if(resource_account_debit(waiter->account, PROCESS_RESOURCE_DEADLINE,
				1) != 0)
			panic("futex: deadline charge mismatch");
		waiter->deadline_charged = false;
	}
	if(waiter->futex_charged) {
		if(resource_account_debit(waiter->account,
				PROCESS_RESOURCE_FUTEX_REGISTRATION, 1) != 0)
			panic("futex: registration charge mismatch");
		waiter->futex_charged = false;
	}
	if(waiter->waiter_charged) {
		if(resource_account_debit(waiter->account, PROCESS_RESOURCE_WAITER,
				1) != 0)
			panic("futex: waiter charge mismatch");
		waiter->waiter_charged = false;
	}
}

static void futex_deadline_expire(void *context, uint64_t generation) {
	futex_waiter_t *waiter = context;
	if(waiter->generation != generation) return;
	if(sched_wait_win(waiter->thread, generation, WAIT_RESULT_TIMEOUT))
		(void)sched_wait_wake(waiter->thread, generation);
}

static int futex_charge_waiter(futex_waiter_t *waiter, uint64_t deadline_ns) {
	int ret = resource_account_charge(waiter->account, PROCESS_RESOURCE_WAITER,
		1);
	if(ret != 0) return ret;
	waiter->waiter_charged = true;
	ret = resource_account_charge(waiter->account,
		PROCESS_RESOURCE_FUTEX_REGISTRATION, 1);
	if(ret != 0) return ret;
	waiter->futex_charged = true;
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(waiter->account,
			PROCESS_RESOURCE_DEADLINE, 1);
		if(ret != 0) return ret;
		waiter->deadline_charged = true;
	}
	return 0;
}

static int futex_publish_waiter(futex_waiter_t *waiter, uint32_t expected,
		uint64_t deadline_ns) {
	address_space_t *address_space = waiter->address_space;
	futex_bucket_t *bucket = waiter->bucket;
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
	else if((ret = futex_load_locked(address_space, waiter->address,
			&value)) == 0 && value != expected)
		ret = -EAGAIN;
	if(ret == 0) {
		list_append(&bucket->waiters, &waiter->bucket_node);
		bucket->waiter_count++;
		waiter->bucket_attached = true;
		list_append(&address_space->futex_waiters, &waiter->range_node);
		address_space->futex_waiter_count++;
		waiter->range_attached = true;
		if(!wait_registration_arm(&waiter->thread->wait_registration,
				waiter->generation, NULL))
			panic("futex: failed atomic waiter publication");
	}
	ranked_spinlock_release(&address_space->futex_range_lock, range_flags);
	ranked_spinlock_release(&address_space->page_table_lock, page_flags);
	if(ret == 0 && waiter->token) {
		ret = wait_token_capability_bind_lookup(waiter->token);
		if(ret == 0)
			ret = sched_wait_link_token_current(waiter->generation,
				waiter->token);
		if(ret != 0)
			(void)sched_wait_win(waiter->thread, waiter->generation,
				WAIT_RESULT_CANCELED);
	}
	if(ret == 0 && deadline_ns != UINT64_MAX) {
		if(clocksource_ns() >= deadline_ns) {
			(void)sched_wait_win(waiter->thread, waiter->generation,
				WAIT_RESULT_TIMEOUT);
		} else {
			ret = deadline_attach(&waiter->deadline, deadline_ns,
				waiter->generation, futex_deadline_expire, waiter);
			if(ret != 0)
				(void)sched_wait_win(waiter->thread, waiter->generation,
					WAIT_RESULT_CANCELED);
		}
	}
	ranked_spinlock_release(&bucket->lock, bucket_flags);
	return ret;
}

static int futex_wait_result_error(wait_result_t result) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_CANCELED: return -ECANCELED;
		case WAIT_RESULT_UNMAPPED: return -EFAULT;
		case WAIT_RESULT_THREAD_DEATH: return -ECANCELED;
		case WAIT_RESULT_CLOSED: return -EPIPE;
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
		ret = wait_token_capability_lookup_bind(process, token_handle, &token);
		if(ret != 0) return ret;
	}

	futex_waiter_t waiter = {
		.address_space = &process->address_space,
		.account = process->resource_account,
		.thread = per_cpu->current_thread,
		.token = token,
		.identity = process->address_space.identity,
		.address = user_address,
	};
	list_init(&waiter.bucket_node);
	list_init(&waiter.range_node);
	list_init(&waiter.invalidation_node);
	deadline_node_init(&waiter.deadline);
	waiter.bucket = &futex_buckets[futex_hash(waiter.identity, user_address)];

	ret = sched_wait_prepare_current(&waiter.generation);
	if(ret != 0) goto out_token;
	ret = futex_charge_waiter(&waiter, deadline_ns);
	if(ret != 0) goto abort;
	ret = sched_wait_set_cleanup_current(waiter.generation,
		WAIT_CLEANUP_SOURCE | (deadline_ns == UINT64_MAX
			? 0 : WAIT_CLEANUP_DEADLINE), futex_waiter_cleanup, &waiter);
	if(ret != 0) goto abort;
	ret = futex_publish_waiter(&waiter, (uint32_t)expected, deadline_ns);
	if(!waiter.range_attached) goto abort;
	if(sched_wait_block_current(waiter.generation)) sched_yield();
	ret = futex_wait_result_error(sched_wait_finish_current(waiter.generation));
	futex_finish_token(token, ret);
	goto out_token;

abort:
	futex_waiter_cleanup(&waiter, waiter.generation);
	if(!sched_wait_abort_current(waiter.generation))
		ret = futex_wait_result_error(
			sched_wait_finish_current(waiter.generation));
out_token:
	if(token) wait_token_object_put(token);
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
	futex_waiter_t *winners[FUTEX_BUCKET_MAX_WAITERS];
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
			futex_waiter_t *waiter = container_of(node, futex_waiter_t,
				bucket_node);
			node = node->next;
			if(!futex_key_matches(waiter, identity, user_address)) continue;
			if(!sched_wait_win(waiter->thread, waiter->generation,
					WAIT_RESULT_CONDITION))
				continue;
			list_remove(&waiter->bucket_node);
			waiter->bucket_attached = false;
			bucket->waiter_count--;
			atomic_fetch_add(&waiter->readers, 1, ATOMIC_RELAXED);
			winners[winner_count++] = waiter;
		}
	}
	ranked_spinlock_release(&bucket->lock, bucket_flags);
	for(uint32_t i = 0; i < winner_count; i++) {
#ifdef ZERO_HOST_TEST
		if(test_backend.wake)
			test_backend.wake(winners[i], WAIT_RESULT_CONDITION);
		else
#endif
			(void)sched_wait_wake(winners[i]->thread, winners[i]->generation);
		atomic_sub_fetch(&winners[i]->readers, 1, ATOMIC_RELEASE);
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
		futex_waiter_t *waiter = container_of(node, futex_waiter_t, range_node);
		node = node->next;
		if(waiter->address < start || waiter->address >= end) continue;
		if(!sched_wait_win(waiter->thread, waiter->generation, result)) continue;
		list_remove(&waiter->range_node);
		waiter->range_attached = false;
		address_space->futex_waiter_count--;
		atomic_fetch_add(&waiter->readers, 1, ATOMIC_RELAXED);
		list_append(&batch->waiters, &waiter->invalidation_node);
	}
	ranked_spinlock_release(&address_space->futex_range_lock, flags);
}

void futex_invalidation_complete(futex_invalidation_batch_t *batch) {
	if(!batch) return;
	list_node_t *node;
	while((node = list_pop(&batch->waiters)) != NULL) {
		futex_waiter_t *waiter = container_of(node, futex_waiter_t,
			invalidation_node);
		futex_waiter_detach_bucket(waiter);
		thread_t *thread = waiter->thread;
		uint64_t generation = waiter->generation;
		atomic_sub_fetch(&waiter->readers, 1, ATOMIC_RELEASE);
		(void)sched_wait_wake(thread, generation);
	}
}
