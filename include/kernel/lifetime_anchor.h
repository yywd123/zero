#pragma once

#include <kernel/kobject.h>
#include <utils/list.h>

#define LIFETIME_ANCHOR_MAX_SUBSCRIBERS 64U

typedef struct lifetime_anchor lifetime_anchor_t;
typedef struct lifetime_subscription lifetime_subscription_t;

typedef enum {
	LIFETIME_DEATH_COMPLETE = 0,
	LIFETIME_DEATH_CLEANUP_DEBT = 1,
} lifetime_death_result_t;

/* Death callbacks run without the anchor lock and must not block. */
typedef lifetime_death_result_t (*lifetime_death_callback_t)(
	kobject_t *subscriber, void *context);

struct lifetime_anchor {
	kobject_t *owner;
	list_node_t subscriptions;
	uint32_t subscriber_count;
	bool sealed;
	bool published;
};

struct lifetime_subscription {
	list_node_t node;
	lifetime_anchor_t *anchor;
	kobject_t *subscriber;
	lifetime_death_callback_t callback;
	void *context;
	volatile uint32_t callback_active;
	volatile uintptr_t callback_owner;
	bool attached;
	bool cleanup_debt;
	bool cancel_requested;
};

void lifetime_anchor_init(lifetime_anchor_t *anchor, kobject_t *owner);
void lifetime_subscription_init(lifetime_subscription_t *subscription);
int lifetime_anchor_bind(lifetime_anchor_t *anchor,
	lifetime_subscription_t *subscription, kobject_t *subscriber,
	lifetime_death_callback_t callback, void *context);
/* Seal rejects all future binds. It is safe to call under an owner state lock. */
bool lifetime_anchor_seal(lifetime_anchor_t *anchor);
/*
 * Publish is one-shot. Removing a subscription hands its anchor-owned
 * subscriber reference to the publisher until the callback has returned.
 */
uint32_t lifetime_anchor_publish_death(lifetime_anchor_t *anchor);
void lifetime_subscription_cleanup_complete(
	lifetime_subscription_t *subscription);
/* Returns false once death publication has acquired the callback. */
bool lifetime_subscription_try_commit(lifetime_subscription_t *subscription);
/*
 * External unbind waits for an active publisher without touching the
 * subscription after the handoff completes. Callback self-unbind only posts
 * cancellation, so it cannot deadlock.
 */
void lifetime_subscription_unbind(lifetime_subscription_t *subscription);
bool lifetime_anchor_is_drained(lifetime_anchor_t *anchor);

#ifdef ZERO_HOST_TEST
typedef void (*lifetime_test_process_retry_t)(kobject_t *owner);
void lifetime_set_test_process_retry(lifetime_test_process_retry_t retry);
#endif
