#include <kernel/wait_operation.h>

#include <kernel/kobject.h>
#include <kernel/resource_domain.h>
#include <kernel/sched.h>
#include <mm/kmalloc.h>
#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

#define WAIT_OPERATION_RESULT_MASK UINT32_MAX

static list_node_t terminal_queue GLOBAL_LIST_HEAD;
static list_node_t retire_queue GLOBAL_LIST_HEAD;
static list_node_t association_put_queue GLOBAL_LIST_HEAD;
static volatile uint32_t wait_operation_reap_busy;
static volatile uint32_t wait_operation_reap_active;
#ifndef ZERO_HOST_TEST
static irq_spinlock_t queue_lock = {0};
#else
static volatile uint32_t host_queue_lock;
static volatile uint32_t host_queues_initialized;
#endif

#ifdef ZERO_HOST_TEST
static wait_operation_test_backend_t test_backend;

void wait_operation_set_test_backend(
		const wait_operation_test_backend_t *backend) {
	test_backend = backend ? *backend : (wait_operation_test_backend_t){0};
}
#endif

static void *wait_operation_allocate(size_t size) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free)
		return test_backend.allocate(size);
#endif
	return kmalloc(size, 0);
}

static void wait_operation_free(void *allocation) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free) {
		test_backend.free(allocation);
		return;
	}
#endif
	kfree(allocation);
}

static uint64_t wait_operation_terminal(wait_result_t result, int32_t detail) {
	return (uint64_t)(uint32_t)result | ((uint64_t)(uint32_t)detail << 32);
}

static irq_flags_t wait_operation_participant_lock(
		wait_operation_t *operation) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&operation->participant_lock);
	return 0;
#else
	return irq_spinlock_acquire(&operation->participant_lock);
#endif
}

static void wait_operation_participant_unlock(wait_operation_t *operation,
		irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&operation->participant_lock);
#else
	irq_spinlock_release(&operation->participant_lock, flags);
#endif
}

static void wait_operation_queue(list_node_t *queue, list_node_t *node) {
#ifdef ZERO_HOST_TEST
	uint32_t expected = 0;
	while(!atomic_compare_exchange_weak(&host_queue_lock, &expected, 1,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) expected = 0;
	if(!host_queues_initialized) {
		list_init(&terminal_queue);
		list_init(&retire_queue);
		list_init(&association_put_queue);
		host_queues_initialized = 1;
	}
	list_append(queue, node);
	atomic_store(&host_queue_lock, 0, ATOMIC_RELEASE);
#else
	irq_flags_t flags = irq_spinlock_acquire(&queue_lock);
	list_append(queue, node);
	irq_spinlock_release(&queue_lock, flags);
#endif
}

static wait_operation_t *wait_operation_pop(list_node_t *queue,
		size_t node_offset) {
#ifdef ZERO_HOST_TEST
	uint32_t expected = 0;
	while(!atomic_compare_exchange_weak(&host_queue_lock, &expected, 1,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) expected = 0;
	if(!host_queues_initialized) {
		list_init(&terminal_queue);
		list_init(&retire_queue);
		list_init(&association_put_queue);
		host_queues_initialized = 1;
	}
	list_node_t *node = list_pop(queue);
	if(node) atomic_add_fetch(&wait_operation_reap_active, 1, ATOMIC_RELEASE);
	atomic_store(&host_queue_lock, 0, ATOMIC_RELEASE);
#else
	irq_flags_t flags = irq_spinlock_acquire(&queue_lock);
	list_node_t *node = list_pop(queue);
	if(node) atomic_add_fetch(&wait_operation_reap_active, 1, ATOMIC_RELEASE);
	irq_spinlock_release(&queue_lock, flags);
#endif
	return node ? (wait_operation_t *)((uintptr_t)node - node_offset) : NULL;
}

int wait_operation_create(resource_account_t *account, size_t allocation_size,
		wait_operation_release_t release, wait_operation_t **out_operation) {
	if(!account || allocation_size < sizeof(wait_operation_t) || !release
			|| !out_operation)
		return -EINVAL;
	*out_operation = NULL;
	int ret = resource_account_charge(account, RESOURCE_WAITERS, 1);
	if(ret != 0) return ret;
	if(!resource_account_try_get(account)) {
		resource_account_debit(account, RESOURCE_WAITERS, 1);
		return -EOBJCLOSED;
	}
	wait_operation_t *operation = wait_operation_allocate(allocation_size);
	if(!operation) {
		resource_account_debit(account, RESOURCE_WAITERS, 1);
		resource_account_release(account);
		return -ENOMEM;
	}
	memset(operation, 0, allocation_size);
	operation->references = 1;
	operation->account = account;
	operation->release = release;
	operation->allocation_size = allocation_size;
	list_init(&operation->terminal_node);
	list_init(&operation->retire_node);
	list_init(&operation->association_put_node);
	*out_operation = operation;
	return 0;
}

bool wait_operation_get(wait_operation_t *operation) {
	if(!operation) return false;
	uint32_t references = atomic_load(&operation->references, ATOMIC_ACQUIRE);
	while(references != 0) {
		if(references == UINT32_MAX) return false;
		if(atomic_compare_exchange_weak(&operation->references, &references,
				references + 1, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
			return true;
	}
	return false;
}

void wait_operation_put(wait_operation_t *operation) {
	if(!operation) return;
	uint32_t references = atomic_load(&operation->references, ATOMIC_ACQUIRE);
	while(1) {
		if(references == 0) panic("wait operation: reference underflow");
		if(atomic_compare_exchange_weak(&operation->references, &references,
				references - 1, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
			break;
	}
	uint32_t remaining = references - 1;
	if(remaining != 0) return;
	uint32_t expected = 0;
	if(!atomic_compare_exchange_strong(&operation->retire_queued, &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		panic("wait operation: duplicate final put");
	wait_operation_queue(&retire_queue, &operation->retire_node);
}

int wait_operation_participant_attach(wait_operation_t *operation,
		wait_operation_participant_t *participant,
		wait_operation_detach_t detach) {
	if(!operation || !participant || !detach || participant->operation
			|| atomic_load(&participant->attached, ATOMIC_ACQUIRE) != 0)
		return -EINVAL;
	if(!wait_operation_get(operation)) return -EOBJCLOSED;
	irq_flags_t flags = wait_operation_participant_lock(operation);
	if(wait_operation_result(operation, NULL) != WAIT_RESULT_NONE) {
		wait_operation_participant_unlock(operation, flags);
		wait_operation_put(operation);
		return -EALREADY;
	}
	participant->operation = operation;
	participant->detach = detach;
	participant->next = operation->participants;
	atomic_store(&participant->attached, 1, ATOMIC_RELEASE);
	operation->participants = participant;
	wait_operation_participant_unlock(operation, flags);
	return 0;
}

bool wait_operation_participant_settle(
		wait_operation_participant_t *participant) {
	if(!participant) return false;
	uint32_t expected = 1;
	if(!atomic_compare_exchange_strong(&participant->attached, &expected, 0,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return false;
	wait_operation_t *operation = participant->operation;
	wait_operation_put(operation);
	return true;
}

bool wait_operation_complete(wait_operation_t *operation,
		wait_result_t result, int32_t detail) {
	if(!operation || result < WAIT_RESULT_CONDITION
			|| result > WAIT_RESULT_THREAD_DEATH)
		return false;
	irq_flags_t flags = wait_operation_participant_lock(operation);
	uint64_t expected = 0;
	if(!atomic_compare_exchange_strong(&operation->terminal, &expected,
			wait_operation_terminal(result, detail), ATOMIC_ACQ_REL,
			ATOMIC_ACQUIRE)) {
		wait_operation_participant_unlock(operation, flags);
		return false;
	}
	wait_operation_participant_unlock(operation, flags);
	if(!wait_operation_get(operation))
		panic("wait operation: terminal winner lost operation");
	uint32_t unqueued = 0;
	if(!atomic_compare_exchange_strong(&operation->terminal_queued, &unqueued, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		panic("wait operation: duplicate terminal queue");
	wait_operation_queue(&terminal_queue, &operation->terminal_node);
	return true;
}

wait_result_t wait_operation_result(const wait_operation_t *operation,
		int32_t *out_detail) {
	if(!operation) return WAIT_RESULT_NONE;
	uint64_t terminal = atomic_load(&operation->terminal, ATOMIC_ACQUIRE);
	if(out_detail) *out_detail = (int32_t)(terminal >> 32);
	return (wait_result_t)(terminal & WAIT_OPERATION_RESULT_MASK);
}

int wait_operation_bind_thread(wait_operation_t *operation,
		struct thread *thread) {
	if(!operation || !thread || operation->thread) return -EINVAL;
	if(!kobject_try_get(&thread->object)) return -EOBJCLOSED;
	operation->thread = thread;
	return 0;
}

void wait_operation_defer_association_put(wait_operation_t *operation) {
	if(!operation) return;
	atomic_add_fetch(&operation->deferred_puts, 1, ATOMIC_ACQ_REL);
	uint32_t expected = 0;
	if(!atomic_compare_exchange_strong(&operation->association_put_queued,
			&expected, 1, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return;
	wait_operation_queue(&association_put_queue,
		&operation->association_put_node);
}

static size_t wait_operation_queue_count(list_node_t *queue) {
	size_t count = 0;
	for(list_node_t *node = queue->next; node != queue; node = node->next)
		count++;
	return count;
}

size_t wait_operation_pending(void) {
	size_t total = 0;
#ifdef ZERO_HOST_TEST
	uint32_t expected = 0;
	while(!atomic_compare_exchange_weak(&host_queue_lock, &expected, 1,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) expected = 0;
	if(!host_queues_initialized) {
		list_init(&terminal_queue);
		list_init(&retire_queue);
		list_init(&association_put_queue);
		host_queues_initialized = 1;
	}
	total = wait_operation_queue_count(&terminal_queue)
		+ wait_operation_queue_count(&association_put_queue)
		+ wait_operation_queue_count(&retire_queue);
	atomic_store(&host_queue_lock, 0, ATOMIC_RELEASE);
#else
	irq_flags_t flags = irq_spinlock_acquire(&queue_lock);
	total = wait_operation_queue_count(&terminal_queue)
		+ wait_operation_queue_count(&association_put_queue)
		+ wait_operation_queue_count(&retire_queue);
	irq_spinlock_release(&queue_lock, flags);
#endif
	total += atomic_load(&wait_operation_reap_active, ATOMIC_ACQUIRE);
	return total;
}

void wait_operation_reap(size_t budget) {
	uint32_t idle = 0;
	if(!atomic_compare_exchange_strong(&wait_operation_reap_busy,
			&idle, 1, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return;
	for(size_t i = 0; i < budget; i++) {
		wait_operation_t *operation = wait_operation_pop(&terminal_queue,
			offsetof(wait_operation_t, terminal_node));
		if(!operation) break;
		bool pending = false;
		for(wait_operation_participant_t *participant = operation->participants;
				participant; participant = participant->next) {
			if(atomic_load(&participant->attached, ATOMIC_ACQUIRE) != 0)
				participant->detach(participant);
			if(atomic_load(&participant->attached, ATOMIC_ACQUIRE) != 0)
				pending = true;
		}
		if(pending) {
			wait_operation_queue(&terminal_queue, &operation->terminal_node);
			atomic_sub_fetch(&wait_operation_reap_active, 1, ATOMIC_RELEASE);
			continue;
		}
		wait_operation_put(operation);
		atomic_sub_fetch(&wait_operation_reap_active, 1, ATOMIC_RELEASE);
	}
	for(size_t i = 0; i < budget; i++) {
		wait_operation_t *operation = wait_operation_pop(&association_put_queue,
			offsetof(wait_operation_t, association_put_node));
		if(!operation) break;
		uint32_t puts = atomic_load(&operation->deferred_puts, ATOMIC_ACQUIRE);
		while(!atomic_compare_exchange_weak(&operation->deferred_puts, &puts, 0,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) { }
#ifdef ZERO_HOST_TEST
		if(test_backend.reap_handoff_hook) test_backend.reap_handoff_hook();
#endif
		atomic_store(&operation->association_put_queued, 0, ATOMIC_RELEASE);
		/*
		 * A producer may have incremented deferred_puts while the queued flag
		 * was still set and therefore skipped enqueueing. Re-arm the queue
		 * after publishing the flag clear so the new put cannot be stranded.
		 */
		if(atomic_load(&operation->deferred_puts, ATOMIC_ACQUIRE) != 0) {
			uint32_t expected = 0;
			if(atomic_compare_exchange_strong(&operation->association_put_queued,
					&expected, 1, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
				wait_operation_queue(&association_put_queue,
					&operation->association_put_node);
		}
		for(uint32_t put = 0; put < puts; put++) wait_operation_put(operation);
		atomic_sub_fetch(&wait_operation_reap_active, 1, ATOMIC_RELEASE);
	}
	for(size_t i = 0; i < budget; i++) {
		wait_operation_t *operation = wait_operation_pop(&retire_queue,
			offsetof(wait_operation_t, retire_node));
		if(!operation) break;
		if(atomic_load(&operation->references, ATOMIC_ACQUIRE) != 0)
			panic("wait operation: retire with references");
		if(operation->thread) kobject_put(&operation->thread->object);
		operation->release(operation);
		if(resource_account_debit(operation->account, RESOURCE_WAITERS, 1) != 0)
			panic("wait operation: quota charge mismatch");
		resource_account_release(operation->account);
		wait_operation_free(operation);
		atomic_sub_fetch(&wait_operation_reap_active, 1, ATOMIC_RELEASE);
	}
	atomic_store(&wait_operation_reap_busy, 0, ATOMIC_RELEASE);
}
