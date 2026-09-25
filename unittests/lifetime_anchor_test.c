#include <pthread.h>
#include <string.h>

#include <kernel/lifetime_anchor.h>
#include <kernel/process.h>
#include <utils/atomic.h>

#include "test.h"

typedef struct lifetime_test_object {
	kobject_t object;
	uint32_t releases;
} lifetime_test_object_t;

typedef struct lifetime_test_callback {
	uint32_t calls;
	bool debt;
} lifetime_test_callback_t;

typedef struct lifetime_embedded_object {
	kobject_t object;
	lifetime_subscription_t subscription;
	volatile uint32_t releases;
	volatile uint32_t callback_entered;
	volatile uint32_t callback_continue;
	bool self_unbind;
	bool drop_unique_reference;
} lifetime_embedded_object_t;

typedef struct lifetime_publish_context {
	lifetime_anchor_t *anchor;
	uint32_t debt;
} lifetime_publish_context_t;

typedef struct lifetime_unbind_context {
	lifetime_subscription_t *subscription;
	volatile uint32_t complete;
} lifetime_unbind_context_t;

static kobject_t *lifetime_retried_owner;
static uint32_t lifetime_retry_count;

static void lifetime_test_release(kobject_t *base) {
	lifetime_test_object_t *object = container_of(base,
		lifetime_test_object_t, object);
	object->releases++;
}

static void lifetime_test_object_init(lifetime_test_object_t *object) {
	memset(object, 0, sizeof(*object));
	kobject_init(&object->object, KOBJECT_TYPE_ENDPOINT, lifetime_test_release);
}

static lifetime_death_result_t lifetime_test_death(kobject_t *subscriber,
		void *context) {
	(void)subscriber;
	lifetime_test_callback_t *callback = context;
	callback->calls++;
	return callback->debt ? LIFETIME_DEATH_CLEANUP_DEBT
		: LIFETIME_DEATH_COMPLETE;
}

static void lifetime_embedded_release(kobject_t *base) {
	lifetime_embedded_object_t *object = container_of(base,
		lifetime_embedded_object_t, object);
	lifetime_subscription_unbind(&object->subscription);
	atomic_add_fetch(&object->releases, 1, ATOMIC_RELEASE);
}

static void lifetime_embedded_init(lifetime_embedded_object_t *object) {
	memset(object, 0, sizeof(*object));
	kobject_init(&object->object, KOBJECT_TYPE_ENDPOINT,
		lifetime_embedded_release);
	lifetime_subscription_init(&object->subscription);
}

static lifetime_death_result_t lifetime_embedded_death(kobject_t *subscriber,
		void *context) {
	(void)subscriber;
	lifetime_embedded_object_t *object = context;
	if(object->self_unbind)
		lifetime_subscription_unbind(&object->subscription);
	if(object->drop_unique_reference) kobject_put(&object->object);
	atomic_store(&object->callback_entered, 1, ATOMIC_RELEASE);
	while(atomic_load(&object->callback_continue, ATOMIC_ACQUIRE) == 0)
		asm volatile("pause");
	return LIFETIME_DEATH_COMPLETE;
}

static void *lifetime_publish_worker(void *context) {
	lifetime_publish_context_t *publish = context;
	publish->debt = lifetime_anchor_publish_death(publish->anchor);
	return NULL;
}

static void *lifetime_unbind_worker(void *context) {
	lifetime_unbind_context_t *unbind = context;
	lifetime_subscription_unbind(unbind->subscription);
	atomic_store(&unbind->complete, 1, ATOMIC_RELEASE);
	return NULL;
}

static void lifetime_test_process_retry(kobject_t *owner) {
	lifetime_retried_owner = owner;
	lifetime_retry_count++;
}

static bool lifetime_debt_retry_test(void) {
	process_t owner = {0};
	kobject_init(&owner.object, KOBJECT_TYPE_PROCESS, lifetime_test_release);
	lifetime_anchor_init(&owner.lifetime_anchor, &owner.object);
	lifetime_test_object_t subscriber;
	lifetime_test_object_init(&subscriber);
	lifetime_subscription_t subscription;
	lifetime_subscription_init(&subscription);
	lifetime_test_callback_t callback = {.debt = true};
	TEST_CHECK(lifetime_anchor_bind(&owner.lifetime_anchor, &subscription,
		&subscriber.object, lifetime_test_death, &callback) == 0);
	TEST_CHECK(lifetime_anchor_seal(&owner.lifetime_anchor));
	TEST_CHECK(lifetime_anchor_publish_death(&owner.lifetime_anchor) == 1);
	lifetime_retried_owner = NULL;
	lifetime_retry_count = 0;
	lifetime_set_test_process_retry(lifetime_test_process_retry);
	lifetime_subscription_cleanup_complete(&subscription);
	lifetime_set_test_process_retry(NULL);
	TEST_CHECK(lifetime_retry_count == 1
		&& lifetime_retried_owner == &owner.object
		&& lifetime_anchor_is_drained(&owner.lifetime_anchor));
	kobject_put(&subscriber.object);
	return true;
}

static bool lifetime_inert_process_async_debt_test(void) {
	process_t owner = {0};
	kobject_init(&owner.object, KOBJECT_TYPE_PROCESS, lifetime_test_release);
	lifetime_anchor_init(&owner.lifetime_anchor, &owner.object);
	process_state_store(&owner, PROCESS_INERT);
	lifetime_test_object_t subscriber;
	lifetime_test_object_init(&subscriber);
	lifetime_subscription_t subscription;
	lifetime_subscription_init(&subscription);
	lifetime_test_callback_t callback = {.debt = true};
	TEST_CHECK(lifetime_anchor_bind(&owner.lifetime_anchor, &subscription,
		&subscriber.object, lifetime_test_death, &callback) == 0);
	TEST_CHECK(lifetime_anchor_seal(&owner.lifetime_anchor));
	TEST_CHECK(lifetime_anchor_publish_death(&owner.lifetime_anchor) == 1);
	/* Model completion after process_release has handed zero-ref storage to reaper. */
	atomic_store(&owner.object.strong_refs, 0, ATOMIC_RELEASE);
	lifetime_subscription_cleanup_complete(&subscription);
	TEST_CHECK(callback.calls == 1
		&& lifetime_anchor_is_drained(&owner.lifetime_anchor));
	kobject_put(&subscriber.object);
	return subscriber.releases == 1;
}

static bool lifetime_handoff_test(bool self_unbind, bool drop_unique_reference) {
	lifetime_test_object_t owner;
	lifetime_test_object_init(&owner);
	lifetime_anchor_t anchor;
	lifetime_anchor_init(&anchor, &owner.object);
	lifetime_embedded_object_t subscriber;
	lifetime_embedded_init(&subscriber);
	subscriber.self_unbind = self_unbind;
	subscriber.drop_unique_reference = drop_unique_reference;
	TEST_CHECK(lifetime_anchor_bind(&anchor, &subscriber.subscription,
		&subscriber.object, lifetime_embedded_death, &subscriber) == 0);
	TEST_CHECK(lifetime_anchor_seal(&anchor));
	lifetime_publish_context_t publish = {.anchor = &anchor};
	pthread_t thread;
	TEST_CHECK(pthread_create(&thread, NULL, lifetime_publish_worker, &publish)
		== 0);
	while(atomic_load(&subscriber.callback_entered, ATOMIC_ACQUIRE) == 0)
		asm volatile("pause");
	lifetime_unbind_context_t unbind = {.subscription = &subscriber.subscription};
	pthread_t unbind_thread;
	if(!self_unbind) {
		TEST_CHECK(pthread_create(&unbind_thread, NULL, lifetime_unbind_worker,
			&unbind) == 0);
		while(!subscriber.subscription.cancel_requested) asm volatile("pause");
		TEST_CHECK(unbind.complete == 0);
	}
	TEST_CHECK(subscriber.releases == 0);
	atomic_store(&subscriber.callback_continue, 1, ATOMIC_RELEASE);
	TEST_CHECK(pthread_join(thread, NULL) == 0 && publish.debt == 0);
	if(!self_unbind)
		TEST_CHECK(pthread_join(unbind_thread, NULL) == 0 && unbind.complete == 1);
	if(!drop_unique_reference) kobject_put(&subscriber.object);
	TEST_CHECK(subscriber.releases == 1 && lifetime_anchor_is_drained(&anchor));
	kobject_put(&owner.object);
	TEST_CHECK(owner.releases == 1);
	return true;
}

bool lifetime_anchor_test(void) {
	lifetime_test_object_t owner;
	lifetime_test_object_t first;
	lifetime_test_object_t second;
	lifetime_test_object_init(&owner);
	lifetime_test_object_init(&first);
	lifetime_test_object_init(&second);
	lifetime_anchor_t anchor;
	lifetime_subscription_t first_subscription;
	lifetime_subscription_t second_subscription;
	lifetime_anchor_init(&anchor, &owner.object);
	lifetime_subscription_init(&first_subscription);
	lifetime_subscription_init(&second_subscription);
	lifetime_test_callback_t first_callback = {0};
	lifetime_test_callback_t second_callback = {.debt = true};

	TEST_CHECK(lifetime_anchor_bind(&anchor, &first_subscription,
		&first.object, lifetime_test_death, &first_callback) == 0);
	TEST_CHECK(lifetime_anchor_bind(&anchor, &second_subscription,
		&second.object, lifetime_test_death, &second_callback) == 0);
	TEST_CHECK(lifetime_anchor_seal(&anchor));
	lifetime_subscription_t rejected;
	lifetime_subscription_init(&rejected);
	TEST_CHECK(lifetime_anchor_bind(&anchor, &rejected, &first.object,
		lifetime_test_death, &first_callback) == -EOBJCLOSED);
	TEST_CHECK(lifetime_anchor_publish_death(&anchor) == 1);
	TEST_CHECK(first_callback.calls == 1 && second_callback.calls == 1);
	TEST_CHECK(!lifetime_anchor_is_drained(&anchor));
	lifetime_subscription_cleanup_complete(&second_subscription);
	TEST_CHECK(lifetime_anchor_is_drained(&anchor));
	lifetime_subscription_unbind(&first_subscription);
	lifetime_subscription_unbind(&second_subscription);

	kobject_put(&first.object);
	kobject_put(&second.object);
	kobject_put(&owner.object);
	TEST_CHECK(first.releases == 1 && second.releases == 1
		&& owner.releases == 1);
	return lifetime_handoff_test(false, true)
		&& lifetime_handoff_test(true, false)
		&& lifetime_handoff_test(true, true)
		&& lifetime_debt_retry_test()
		&& lifetime_inert_process_async_debt_test();
}
