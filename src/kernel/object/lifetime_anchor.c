#include <kernel/lifetime_anchor.h>

#include <kernel/process.h>
#ifndef ZERO_HOST_TEST
#include <kernel/cpu.h>
#endif

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/lock.h>
#include <utils/memutils.h>

static ranked_spinlock_t lifetime_lock = RANKED_SPINLOCK_INITIALIZER(
	LOCK_RANK_LIFETIME, "lifetime");

#ifdef ZERO_HOST_TEST
static _Thread_local uint8_t lifetime_callback_token;
static lifetime_test_process_retry_t lifetime_test_process_retry;

void lifetime_set_test_process_retry(lifetime_test_process_retry_t retry) {
	lifetime_test_process_retry = retry;
}
#endif

static uintptr_t lifetime_callback_owner(void) {
#ifdef ZERO_HOST_TEST
	return (uintptr_t)&lifetime_callback_token;
#else
	return (uintptr_t)per_cpu;
#endif
}

static irq_flags_t lifetime_lock_acquire(void) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&lifetime_lock.raw);
	return 0;
#else
	return ranked_spinlock_acquire(&lifetime_lock);
#endif
}

static void lifetime_lock_release(irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&lifetime_lock.raw);
#else
	ranked_spinlock_release(&lifetime_lock, flags);
#endif
}

typedef struct lifetime_release_pair {
	kobject_t *subscriber;
	process_t *owner_retry;
} lifetime_release_pair_t;

static lifetime_release_pair_t lifetime_subscription_clear_locked(
		lifetime_subscription_t *subscription) {
	lifetime_anchor_t *anchor = subscription->anchor;
	bool completed_debt = subscription->cleanup_debt;
	lifetime_release_pair_t release = {
		.subscriber = subscription->subscriber,
	};
	if(subscription->attached) {
		list_remove(&subscription->node);
		list_init(&subscription->node);
		subscription->attached = false;
	}
	if(anchor) {
		if(anchor->subscriber_count == 0)
			panic("lifetime anchor: subscriber count underflow");
		anchor->subscriber_count--;
		if(completed_debt && anchor->subscriber_count == 0 && anchor->sealed
				&& anchor->published
				&& anchor->owner->type == KOBJECT_TYPE_PROCESS
				&& kobject_try_get(anchor->owner))
			release.owner_retry = container_of(anchor->owner, process_t, object);
	}
	subscription->anchor = NULL;
	subscription->subscriber = NULL;
	subscription->callback = NULL;
	subscription->context = NULL;
	subscription->cleanup_debt = false;
	subscription->cancel_requested = false;
	return release;
}

static void lifetime_release(lifetime_release_pair_t release) {
	if(release.subscriber) kobject_put(release.subscriber);
	if(release.owner_retry) {
#ifdef ZERO_HOST_TEST
		if(lifetime_test_process_retry)
			lifetime_test_process_retry(&release.owner_retry->object);
		else
#endif
		process_retire(release.owner_retry);
		kobject_put(&release.owner_retry->object);
	}
}

void lifetime_anchor_init(lifetime_anchor_t *anchor, kobject_t *owner) {
	if(!anchor || !owner) panic("lifetime anchor: invalid initialization");
	memset(anchor, 0, sizeof(*anchor));
	anchor->owner = owner;
	list_init(&anchor->subscriptions);
}

void lifetime_subscription_init(lifetime_subscription_t *subscription) {
	if(!subscription) return;
	memset(subscription, 0, sizeof(*subscription));
	list_init(&subscription->node);
}

int lifetime_anchor_bind(lifetime_anchor_t *anchor,
		lifetime_subscription_t *subscription, kobject_t *subscriber,
		lifetime_death_callback_t callback, void *context) {
	if(!anchor || !anchor->owner || !subscription || !subscriber || !callback)
		return -EINVAL;
	if(!kobject_try_get(subscriber)) return -EOBJCLOSED;

	irq_flags_t flags = lifetime_lock_acquire();
	int ret = 0;
	if(anchor->sealed) ret = -EOBJCLOSED;
	else if(subscription->anchor || subscription->attached
			|| atomic_load(&subscription->callback_active, ATOMIC_RELAXED) != 0)
		ret = -EALREADY;
	else if(anchor->subscriber_count >= LIFETIME_ANCHOR_MAX_SUBSCRIBERS)
		ret = -ENOSPC;
	else {
		subscription->anchor = anchor;
		subscription->subscriber = subscriber;
		subscription->callback = callback;
		subscription->context = context;
		subscription->attached = true;
		list_append(&anchor->subscriptions, &subscription->node);
		anchor->subscriber_count++;
	}
	lifetime_lock_release(flags);
	if(ret != 0) {
		kobject_put(subscriber);
	}
	return ret;
}

bool lifetime_anchor_seal(lifetime_anchor_t *anchor) {
	if(!anchor) return false;
	irq_flags_t flags = lifetime_lock_acquire();
	bool first = !anchor->sealed;
	anchor->sealed = true;
	lifetime_lock_release(flags);
	return first;
}

uint32_t lifetime_anchor_publish_death(lifetime_anchor_t *anchor) {
	if(!anchor) return 0;
	lifetime_subscription_t *batch[LIFETIME_ANCHOR_MAX_SUBSCRIBERS];
	uint32_t count = 0;
	irq_flags_t flags = lifetime_lock_acquire();
	if(!anchor->sealed)
		panic("lifetime anchor: death published before seal");
	if(anchor->published) {
		lifetime_lock_release(flags);
		panic("lifetime anchor: duplicate death publication");
	}
	anchor->published = true;
	while(!list_empty(&anchor->subscriptions)) {
		if(count == LIFETIME_ANCHOR_MAX_SUBSCRIBERS)
			panic("lifetime anchor: subscriber bound exceeded");
		lifetime_subscription_t *subscription = container_of(
			anchor->subscriptions.next, lifetime_subscription_t, node);
		list_remove(&subscription->node);
		list_init(&subscription->node);
		subscription->attached = false;
		atomic_store(&subscription->callback_active, 1, ATOMIC_RELEASE);
		batch[count++] = subscription;
	}
	lifetime_lock_release(flags);

	uint32_t debt = 0;
	for(uint32_t i = 0; i < count; i++) {
		lifetime_subscription_t *subscription = batch[i];
		/* callback_active transfers sole subscription cleanup to this loop. */
		atomic_store(&subscription->callback_owner, lifetime_callback_owner(),
			ATOMIC_RELEASE);
		lifetime_death_result_t result = subscription->callback(
			subscription->subscriber, subscription->context);
		lifetime_release_pair_t release = {0};
		flags = lifetime_lock_acquire();
		atomic_store(&subscription->callback_owner, 0, ATOMIC_RELEASE);
		atomic_store(&subscription->callback_active, 0, ATOMIC_RELEASE);
		if(result == LIFETIME_DEATH_CLEANUP_DEBT
				&& !subscription->cancel_requested) {
			subscription->cleanup_debt = true;
			debt++;
		} else {
			release = lifetime_subscription_clear_locked(subscription);
		}
		lifetime_lock_release(flags);
		lifetime_release(release);
	}
	return debt;
}

void lifetime_subscription_cleanup_complete(
		lifetime_subscription_t *subscription) {
	if(!subscription) return;
	lifetime_release_pair_t release = {0};
	irq_flags_t flags = lifetime_lock_acquire();
	if(subscription->cleanup_debt
			&& atomic_load(&subscription->callback_active, ATOMIC_RELAXED) == 0)
		release = lifetime_subscription_clear_locked(subscription);
	lifetime_lock_release(flags);
	lifetime_release(release);
}

bool lifetime_subscription_try_commit(lifetime_subscription_t *subscription) {
	if(!subscription) return false;
	lifetime_release_pair_t release = {0};
	irq_flags_t flags = lifetime_lock_acquire();
	bool committed = subscription->attached && subscription->anchor
		&& atomic_load(&subscription->callback_active, ATOMIC_RELAXED) == 0;
	if(committed) release = lifetime_subscription_clear_locked(subscription);
	lifetime_lock_release(flags);
	lifetime_release(release);
	return committed;
}

void lifetime_subscription_unbind(lifetime_subscription_t *subscription) {
	if(!subscription) return;
	lifetime_release_pair_t release = {0};
	bool wait_for_publisher = false;
	kobject_t *wait_reference = NULL;
	irq_flags_t flags = lifetime_lock_acquire();
	if(atomic_load(&subscription->callback_active, ATOMIC_RELAXED) != 0) {
		subscription->cancel_requested = true;
		wait_for_publisher = atomic_load(&subscription->callback_owner,
			ATOMIC_ACQUIRE) != lifetime_callback_owner();
		if(wait_for_publisher) {
			wait_reference = subscription->subscriber;
			if(!wait_reference || !kobject_try_get(wait_reference))
				panic("lifetime anchor: active subscriber reference lost");
		}
	} else if(subscription->anchor)
		release = lifetime_subscription_clear_locked(subscription);
	lifetime_lock_release(flags);
	lifetime_release(release);
	if(wait_for_publisher)
		while(atomic_load(&subscription->callback_active, ATOMIC_ACQUIRE) != 0)
			asm volatile("pause");
	if(wait_reference) kobject_put(wait_reference);
}

bool lifetime_anchor_is_drained(lifetime_anchor_t *anchor) {
	if(!anchor) return true;
	irq_flags_t flags = lifetime_lock_acquire();
	bool drained = anchor->sealed && anchor->published
		&& anchor->subscriber_count == 0
		&& list_empty(&anchor->subscriptions);
	lifetime_lock_release(flags);
	return drained;
}
