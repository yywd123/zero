#include <kernel/deadline.h>

#include <kernel/panic.h>
#include <utils/lock.h>

static ranked_spinlock_t deadline_lock = RANKED_SPINLOCK_INITIALIZER(
	LOCK_RANK_DEADLINE, "deadline");
static list_node_t deadline_queue;
static size_t deadline_queue_count;

#ifdef ZERO_HOST_TEST
static deadline_test_backend_t test_backend;

void deadline_set_test_backend(const deadline_test_backend_t *backend) {
	test_backend = backend ? *backend : (deadline_test_backend_t){0};
}
#endif

static irq_flags_t deadline_queue_lock(void) {
#ifdef ZERO_HOST_TEST
	if(test_backend.lock && test_backend.unlock) {
		test_backend.lock();
		return 0;
	}
#endif
	return ranked_spinlock_acquire(&deadline_lock);
}

static void deadline_queue_unlock(irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	if(test_backend.lock && test_backend.unlock) {
		test_backend.unlock();
		return;
	}
#endif
	ranked_spinlock_release(&deadline_lock, flags);
}

void deadline_init(void) {
	irq_flags_t flags = deadline_queue_lock();
	list_init(&deadline_queue);
	deadline_queue_count = 0;
	deadline_queue_unlock(flags);
}

void deadline_node_init(deadline_node_t *node) {
	if(!node) return;
	list_init(&node->queue_node);
	node->deadline_ns = UINT64_MAX;
	node->generation = 0;
	node->expire = NULL;
	node->context = NULL;
	node->state = DEADLINE_NODE_DETACHED;
}

int deadline_attach(deadline_node_t *node, uint64_t deadline_ns,
		uint64_t generation, deadline_expire_t expire, void *context) {
	int ret = deadline_reserve(node, deadline_ns, generation, expire, context);
	if(ret == 0) {
		irq_flags_t flags = deadline_queue_lock();
		if(node->state != DEADLINE_NODE_RESERVED
				|| node->generation != generation)
			panic("deadline: reserved node lost before activation");
		node->state = DEADLINE_NODE_ACCEPTED;
		deadline_queue_unlock(flags);
		if(!deadline_try_activate(node, generation))
			panic("deadline: accepted node lost before activation");
	}
	return ret;
}

int deadline_reserve(deadline_node_t *node, uint64_t deadline_ns,
		uint64_t generation, deadline_expire_t expire, void *context) {
	if(!node || deadline_ns == UINT64_MAX || generation == 0 || !expire)
		return -EINVAL;

	irq_flags_t flags = deadline_queue_lock();
	if(node->state != DEADLINE_NODE_DETACHED
			|| !list_empty(&node->queue_node)) {
		deadline_queue_unlock(flags);
		return -EBUSY;
	}
	if(deadline_queue_count == DEADLINE_GLOBAL_CAPACITY) {
		deadline_queue_unlock(flags);
		return -ENOSPC;
	}
	node->deadline_ns = deadline_ns;
	node->generation = generation;
	node->expire = expire;
	node->context = context;
	node->state = DEADLINE_NODE_RESERVED;
	deadline_queue_count++;
	deadline_queue_unlock(flags);
	return 0;
}

bool deadline_try_activate(deadline_node_t *node, uint64_t generation) {
	if(!node || generation == 0) return false;
	irq_flags_t flags = deadline_queue_lock();
	if(node->state != DEADLINE_NODE_ACCEPTED || node->generation != generation) {
		deadline_queue_unlock(flags);
		return false;
	}
	if(!list_empty(&node->queue_node)) panic("deadline: linked reservation");
	node->state = DEADLINE_NODE_ATTACHED;

	list_node_t *position;
	list_for_each(position, &deadline_queue) {
		deadline_node_t *queued = container_of(position, deadline_node_t,
			queue_node);
		if(node->deadline_ns < queued->deadline_ns) break;
	}
	__list_insert(&node->queue_node, position->prev, position);
	deadline_queue_unlock(flags);
	return true;
}

bool deadline_accept(deadline_node_t *node, uint64_t generation,
		uint64_t now_ns) {
	if(!node || generation == 0) return false;
	irq_flags_t flags = deadline_queue_lock();
	bool accepted = node->state == DEADLINE_NODE_RESERVED
		&& node->generation == generation && now_ns < node->deadline_ns;
	if(accepted) node->state = DEADLINE_NODE_ACCEPTED;
	deadline_queue_unlock(flags);
	return accepted;
}

bool deadline_detach(deadline_node_t *node, uint64_t generation) {
	if(!node || generation == 0) return false;
	for(;;) {
		irq_flags_t flags = deadline_queue_lock();
		if(node->generation != generation) {
			deadline_queue_unlock(flags);
			return false;
		}
		if(node->state == DEADLINE_NODE_ATTACHED
				|| node->state == DEADLINE_NODE_RESERVED
				|| node->state == DEADLINE_NODE_ACCEPTED) {
			if(node->state == DEADLINE_NODE_ATTACHED)
				list_remove(&node->queue_node);
			deadline_queue_count--;
			node->state = DEADLINE_NODE_DETACHED;
			deadline_queue_unlock(flags);
			return true;
		}
		if(node->state != DEADLINE_NODE_EXPIRING) {
			deadline_queue_unlock(flags);
			return false;
		}
		deadline_queue_unlock(flags);
		asm volatile("pause");
	}
}

bool deadline_try_detach(deadline_node_t *node, uint64_t generation) {
	if(!node || generation == 0) return false;
	irq_flags_t flags = deadline_queue_lock();
	if(node->generation != generation) {
		deadline_queue_unlock(flags);
		return true;
	}
	if(node->state == DEADLINE_NODE_ATTACHED
			|| node->state == DEADLINE_NODE_RESERVED
			|| node->state == DEADLINE_NODE_ACCEPTED) {
		if(node->state == DEADLINE_NODE_ATTACHED)
			list_remove(&node->queue_node);
		deadline_queue_count--;
		node->state = DEADLINE_NODE_DETACHED;
		deadline_queue_unlock(flags);
		return true;
	}
	bool detached = node->state == DEADLINE_NODE_DETACHED;
	deadline_queue_unlock(flags);
	return detached;
}

size_t deadline_process_expired_budget(uint64_t now_ns, size_t budget,
		bool *out_more_expired) {
	size_t processed = 0;
	if(out_more_expired) *out_more_expired = false;
	while(processed < budget) {
		irq_flags_t flags = deadline_queue_lock();
		if(list_empty(&deadline_queue)) {
			deadline_queue_unlock(flags);
			break;
		}
		deadline_node_t *node = container_of(deadline_queue.next,
			deadline_node_t, queue_node);
		if(node->deadline_ns > now_ns) {
			deadline_queue_unlock(flags);
			break;
		}
		list_remove(&node->queue_node);
		deadline_queue_count--;
		node->state = DEADLINE_NODE_EXPIRING;
		uint64_t generation = node->generation;
		deadline_expire_t expire = node->expire;
		void *context = node->context;
		deadline_queue_unlock(flags);

		expire(context, generation);

		flags = deadline_queue_lock();
		if(node->state != DEADLINE_NODE_EXPIRING
				|| node->generation != generation)
			panic("deadline: node changed during expiration");
		node->state = DEADLINE_NODE_DETACHED;
		deadline_queue_unlock(flags);
		processed++;
	}
	if(out_more_expired) {
		irq_flags_t flags = deadline_queue_lock();
		if(!list_empty(&deadline_queue)) {
			deadline_node_t *node = container_of(deadline_queue.next,
				deadline_node_t, queue_node);
			*out_more_expired = node->deadline_ns <= now_ns;
		}
		deadline_queue_unlock(flags);
	}
	return processed;
}

size_t deadline_process_expired(uint64_t now_ns) {
	return deadline_process_expired_budget(now_ns, SIZE_MAX, NULL);
}
