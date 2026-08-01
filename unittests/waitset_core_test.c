#include <pthread.h>
#include <stdlib.h>

#include <kernel/resource_domain.h>
#include <kernel/waitset_core.h>

#include "test.h"

typedef struct synthetic_source {
	pthread_mutex_t lock;
	bool ready;
	int arm_result;
	waitset_core_source_wait_t *armed;
	waitset_core_source_wait_t *collected;
	uint32_t arm_calls;
	uint32_t detach_calls;
} synthetic_source_t;

typedef struct signal_argument {
	synthetic_source_t *source;
	volatile uint32_t *start;
	bool result;
} signal_argument_t;

static uint32_t allocations;
static uint32_t frees;
static bool fail_allocation;

static void owner_release(void *owner) {
	(*(uint32_t *)owner)++;
}

static void *test_allocate(size_t size) {
	if(fail_allocation) return NULL;
	allocations++;
	return calloc(1, size);
}

static void test_free(void *allocation) {
	if(allocation) frees++;
	free(allocation);
}

static void account_release(resource_account_t *account) {
	(void)account;
}

static bool account_init(resource_account_t *account, uint64_t waiter_quota) {
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = UINT64_MAX;
	quotas[RESOURCE_WAITERS] = waiter_quota;
	return resource_account_init(account, quotas, RESOURCE_CATEGORY_COUNT,
		account_release) == 0;
}

static void drain_wait_operations(void) {
	for(uint32_t pass = 0; pass < 64 && wait_operation_pending() != 0; pass++)
		wait_operation_reap(32);
}

static bool source_ready(void *opaque) {
	synthetic_source_t *source = opaque;
	TEST_CHECK(pthread_mutex_lock(&source->lock) == 0);
	bool ready = source->ready;
	TEST_CHECK(pthread_mutex_unlock(&source->lock) == 0);
	return ready;
}

static int source_attach_and_arm(void *opaque, wait_operation_t *operation,
		waitset_core_source_wait_t *source_wait) {
	synthetic_source_t *source = opaque;
	if(pthread_mutex_lock(&source->lock) != 0) return -EIO;
	source->arm_calls++;
	int result = source->arm_result;
	if(result == 0) result = waitset_core_source_attach(operation, source_wait);
	if(result == 0 && source->ready) {
		(void)wait_operation_participant_settle(&source_wait->participant);
		result = 1;
	}
	if(result == 0) {
		if(source->armed) result = -EBUSY;
		else source->armed = source_wait;
	}
	if(result < 0 && source_wait->participant.operation)
		(void)wait_operation_participant_settle(&source_wait->participant);
	(void)pthread_mutex_unlock(&source->lock);
	return result;
}

static bool source_try_detach(void *opaque,
		waitset_core_source_wait_t *source_wait) {
	synthetic_source_t *source = opaque;
	if(pthread_mutex_lock(&source->lock) != 0) return false;
	source->detach_calls++;
	bool detached = true;
	if(source->armed == source_wait) source->armed = NULL;
	else if(source->collected == source_wait) detached = false;
	(void)pthread_mutex_unlock(&source->lock);
	return detached;
}

static bool source_signal(synthetic_source_t *source) {
	if(pthread_mutex_lock(&source->lock) != 0) return false;
	source->ready = true;
	waitset_core_source_wait_t *source_wait = source->armed;
	if(source_wait) {
		source->armed = NULL;
		source->collected = source_wait;
		if(!wait_operation_get(source_wait->participant.operation)) {
			(void)pthread_mutex_unlock(&source->lock);
			return false;
		}
	}
	(void)pthread_mutex_unlock(&source->lock);
	if(!source_wait) return true;
	(void)wait_operation_complete(source_wait->participant.operation,
		WAIT_RESULT_CONDITION, 0);
	(void)wait_operation_participant_settle(&source_wait->participant);
	if(pthread_mutex_lock(&source->lock) != 0) return false;
	source->collected = NULL;
	(void)pthread_mutex_unlock(&source->lock);
	wait_operation_put(source_wait->participant.operation);
	return true;
}

static void *signal_worker(void *opaque) {
	signal_argument_t *argument = opaque;
	while(!atomic_load(argument->start, ATOMIC_ACQUIRE)) { }
	argument->result = source_signal(argument->source);
	return NULL;
}

static const waitset_core_source_ops_t source_ops = {
	.attach_and_arm = source_attach_and_arm,
	.try_detach = source_try_detach,
	.is_ready = source_ready,
};

static bool source_init(synthetic_source_t *source, bool ready) {
	*source = (synthetic_source_t){.ready = ready};
	return pthread_mutex_init(&source->lock, NULL) == 0;
}

static bool source_clean(synthetic_source_t *source) {
	bool clean = source->armed == NULL && source->collected == NULL;
	(void)pthread_mutex_destroy(&source->lock);
	return clean;
}

static bool waiter_usage(resource_account_t *account, uint64_t expected) {
	uint64_t usage = 0;
	uint64_t quota = 0;
	return resource_account_read(account, RESOURCE_WAITERS, &usage, &quota) == 0
		&& usage == expected;
}

static bool test_registration_mutation(void) {
	waitset_core_t core;
	waitset_core_registration_t *slots[2] = {(void *)1, (void *)1};
	synthetic_source_t first_source;
	synthetic_source_t second_source;
	TEST_CHECK(source_init(&first_source, false));
	TEST_CHECK(source_init(&second_source, false));
	waitset_core_registration_t first = {1, &source_ops, &first_source};
	waitset_core_registration_t duplicate = {1, &source_ops, &second_source};
	waitset_core_registration_t second = {2, &source_ops, &second_source};
	waitset_core_registration_t third = {3, &source_ops, &second_source};
	TEST_CHECK(waitset_core_init(&core, slots, TEST_ARRAY_SIZE(slots)) == 0);
	TEST_CHECK(slots[0] == NULL && slots[1] == NULL);
	TEST_CHECK(waitset_core_add(&core, &first) == 0);
	TEST_CHECK(waitset_core_add(&core, &first) == -EEXIST);
	TEST_CHECK(waitset_core_add(&core, &duplicate) == -EEXIST);
	TEST_CHECK(waitset_core_add(&core, &second) == 0);
	TEST_CHECK(waitset_core_add(&core, &third) == -ENOSPC);
	waitset_core_registration_t *removed = NULL;
	TEST_CHECK(waitset_core_remove(&core, 1, &removed) == 0 && removed == &first);
	TEST_CHECK(waitset_core_remove(&core, 1, &removed) == -ENOENT
		&& removed == NULL);
	TEST_CHECK(waitset_core_add(&core, &third) == 0);
	TEST_CHECK(source_clean(&first_source));
	TEST_CHECK(source_clean(&second_source));
	return true;
}

static bool test_ready_before_arm_and_active_exclusion(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	waitset_core_t core;
	waitset_core_registration_t *slots[1];
	synthetic_source_t source;
	TEST_CHECK(source_init(&source, true));
	waitset_core_registration_t registration = {11, &source_ops, &source};
	TEST_CHECK(waitset_core_init(&core, slots, 1) == 0);
	TEST_CHECK(waitset_core_add(&core, &registration) == 0);
	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == 0 && wait);
	TEST_CHECK(wait_operation_result(waitset_core_wait_operation(wait), NULL)
		== WAIT_RESULT_CONDITION);
	TEST_CHECK(source.arm_calls == 1 && source.armed == NULL);
	TEST_CHECK(waitset_core_add(&core, &registration) == -EBUSY);
	TEST_CHECK(waitset_core_wait_begin(&core, &account,
		&(waitset_core_wait_t *){0}) == -EBUSY);
	waitset_core_record_t record;
	waitset_core_scan_t scan;
	TEST_CHECK(waitset_core_wait_scan(wait, &record, 1, &scan) == 0);
	TEST_CHECK(scan.record_count == 1 && record.registration_id == 11);
	TEST_CHECK(waitset_core_wait_end(wait, &scan) == 0);
	drain_wait_operations();
	TEST_CHECK(wait_operation_pending() == 0 && waiter_usage(&account, 0));
	TEST_CHECK(source_clean(&source));
	resource_account_release(&account);
	return true;
}

static bool test_signal_and_external_terminal_cleanup(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	waitset_core_t core;
	waitset_core_registration_t *slots[2];
	synthetic_source_t first_source;
	synthetic_source_t second_source;
	TEST_CHECK(source_init(&first_source, false));
	TEST_CHECK(source_init(&second_source, false));
	waitset_core_registration_t first = {21, &source_ops, &first_source};
	waitset_core_registration_t second = {22, &source_ops, &second_source};
	TEST_CHECK(waitset_core_init(&core, slots, 2) == 0);
	TEST_CHECK(waitset_core_add(&core, &first) == 0);
	TEST_CHECK(waitset_core_add(&core, &second) == 0);
	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == 0);
	TEST_CHECK(first_source.armed && second_source.armed);
	TEST_CHECK(source_signal(&second_source));
	drain_wait_operations();
	TEST_CHECK(first_source.armed == NULL && second_source.armed == NULL);
	waitset_core_record_t record;
	waitset_core_scan_t scan;
	TEST_CHECK(waitset_core_wait_scan(wait, &record, 1, &scan) == 0);
	TEST_CHECK(scan.record_count == 1 && record.registration_id == 22);
	TEST_CHECK(waitset_core_wait_end(wait, &scan) == 0);
	drain_wait_operations();

	first_source.ready = false;
	second_source.ready = false;
	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == 0);
	TEST_CHECK(wait_operation_complete(waitset_core_wait_operation(wait),
		WAIT_RESULT_REVOKED, -ESTALE));
	drain_wait_operations();
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(waitset_core_wait_operation(wait), &detail)
		== WAIT_RESULT_REVOKED && detail == -ESTALE);
	TEST_CHECK(waitset_core_wait_scan(wait, NULL, 0, &scan) == 0
		&& scan.record_count == 0);
	TEST_CHECK(waitset_core_wait_end(wait, NULL) == 0);
	drain_wait_operations();
	TEST_CHECK(wait_operation_pending() == 0 && waiter_usage(&account, 0));
	TEST_CHECK(source_clean(&first_source));
	TEST_CHECK(source_clean(&second_source));
	resource_account_release(&account);
	return true;
}

static bool test_concurrent_sources_and_stale_end(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 2));
	waitset_core_t core;
	waitset_core_registration_t *slots[2];
	synthetic_source_t sources[2];
	waitset_core_registration_t registrations[2];
	TEST_CHECK(waitset_core_init(&core, slots, 2) == 0);
	for(uint32_t i = 0; i < 2; i++) {
		TEST_CHECK(source_init(&sources[i], false));
		registrations[i] = (waitset_core_registration_t) {
			.id = 41 + i,
			.ops = &source_ops,
			.source = &sources[i],
		};
		TEST_CHECK(waitset_core_add(&core, &registrations[i]) == 0);
	}

	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == 0);
	volatile uint32_t start = 0;
	signal_argument_t arguments[2] = {
		{&sources[0], &start, false},
		{&sources[1], &start, false},
	};
	pthread_t workers[2];
	for(uint32_t i = 0; i < 2; i++)
		TEST_CHECK(pthread_create(&workers[i], NULL, signal_worker,
			&arguments[i]) == 0);
	atomic_store(&start, 1, ATOMIC_RELEASE);
	for(uint32_t i = 0; i < 2; i++) {
		TEST_CHECK(pthread_join(workers[i], NULL) == 0);
		TEST_CHECK(arguments[i].result);
	}
	drain_wait_operations();
	TEST_CHECK(wait_operation_result(waitset_core_wait_operation(wait), NULL)
		== WAIT_RESULT_CONDITION);
	TEST_CHECK(sources[0].armed == NULL && sources[1].armed == NULL
		&& sources[0].collected == NULL && sources[1].collected == NULL);
	waitset_core_record_t records[2];
	waitset_core_scan_t scan;
	TEST_CHECK(waitset_core_wait_scan(wait, records, 2, &scan) == 0
		&& scan.record_count == 2);
	wait_operation_t *old_operation = waitset_core_wait_operation(wait);
	TEST_CHECK(wait_operation_get(old_operation));
	TEST_CHECK(waitset_core_wait_end(wait, &scan) == 0);
	drain_wait_operations();

	for(uint32_t i = 0; i < 2; i++) {
		TEST_CHECK(pthread_mutex_lock(&sources[i].lock) == 0);
		sources[i].ready = false;
		TEST_CHECK(pthread_mutex_unlock(&sources[i].lock) == 0);
	}
	waitset_core_wait_t *new_wait = NULL;
	TEST_CHECK(waitset_core_wait_begin(&core, &account, &new_wait) == 0);
	TEST_CHECK(waitset_core_wait_end(wait, NULL) == -EALREADY);
	TEST_CHECK(core.active_wait == new_wait && core.active == 1);
	TEST_CHECK(wait_operation_complete(waitset_core_wait_operation(new_wait),
		WAIT_RESULT_CANCELED, 0));
	drain_wait_operations();
	TEST_CHECK(waitset_core_wait_scan(new_wait, NULL, 0, &scan) == 0);
	TEST_CHECK(waitset_core_wait_end(new_wait, NULL) == 0);
	wait_operation_put(old_operation);
	drain_wait_operations();
	TEST_CHECK(wait_operation_pending() == 0 && waiter_usage(&account, 0));
	for(uint32_t i = 0; i < 2; i++) TEST_CHECK(source_clean(&sources[i]));
	resource_account_release(&account);
	return true;
}

static bool test_arm_failure_and_resource_failures(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	waitset_core_t core;
	waitset_core_registration_t *slots[2];
	synthetic_source_t first_source;
	synthetic_source_t second_source;
	TEST_CHECK(source_init(&first_source, false));
	TEST_CHECK(source_init(&second_source, false));
	second_source.arm_result = -EIO;
	waitset_core_registration_t first = {31, &source_ops, &first_source};
	waitset_core_registration_t second = {32, &source_ops, &second_source};
	TEST_CHECK(waitset_core_init(&core, slots, 2) == 0);
	TEST_CHECK(waitset_core_add(&core, &first) == 0);
	TEST_CHECK(waitset_core_add(&core, &second) == 0);
	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == 0 && wait);
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(waitset_core_wait_operation(wait), &detail)
		== WAIT_RESULT_CANCELED && detail == -EIO);
	drain_wait_operations();
	TEST_CHECK(first_source.armed == NULL && second_source.armed == NULL);
	waitset_core_scan_t scan;
	TEST_CHECK(waitset_core_wait_scan(wait, NULL, 0, &scan) == 0);
	TEST_CHECK(waitset_core_wait_end(wait, NULL) == 0);
	drain_wait_operations();
	TEST_CHECK(waiter_usage(&account, 0));

	resource_account_t no_quota;
	TEST_CHECK(account_init(&no_quota, 0));
	TEST_CHECK(waitset_core_wait_begin(&core, &no_quota, &wait) == -EDQUOT
		&& wait == NULL);
	fail_allocation = true;
	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == -ENOMEM
		&& wait == NULL);
	fail_allocation = false;
	TEST_CHECK(core.active == 0 && waiter_usage(&account, 0));
	resource_account_release(&no_quota);
	TEST_CHECK(source_clean(&first_source));
	TEST_CHECK(source_clean(&second_source));
	resource_account_release(&account);
	return true;
}

static bool test_more_and_cursor_commit(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	waitset_core_t core;
	waitset_core_registration_t *slots[3];
	synthetic_source_t sources[3];
	waitset_core_registration_t registrations[3];
	TEST_CHECK(waitset_core_init(&core, slots, 3) == 0);
	for(uint32_t i = 0; i < 3; i++) {
		TEST_CHECK(source_init(&sources[i], true));
		registrations[i] = (waitset_core_registration_t) {
			.id = i + 1,
			.ops = &source_ops,
			.source = &sources[i],
		};
		TEST_CHECK(waitset_core_add(&core, &registrations[i]) == 0);
	}
	waitset_core_record_t records[2];
	waitset_core_scan_t scan;
	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == 0);
	TEST_CHECK(waitset_core_wait_scan(wait, records, 2, &scan) == 0);
	TEST_CHECK(scan.record_count == 2 && scan.more
		&& records[0].registration_id == 1
		&& records[1].registration_id == 2);
	TEST_CHECK(waitset_core_wait_end(wait, NULL) == 0);
	drain_wait_operations();

	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == 0);
	TEST_CHECK(waitset_core_wait_scan(wait, records, 2, &scan) == 0);
	TEST_CHECK(records[0].registration_id == 1
		&& records[1].registration_id == 2);
	TEST_CHECK(waitset_core_wait_end(wait, &scan) == 0);
	drain_wait_operations();

	TEST_CHECK(waitset_core_wait_begin(&core, &account, &wait) == 0);
	TEST_CHECK(waitset_core_wait_scan(wait, records, 2, &scan) == 0);
	TEST_CHECK(records[0].registration_id == 3
		&& records[1].registration_id == 1);
	TEST_CHECK(waitset_core_wait_end(wait, &scan) == 0);
	drain_wait_operations();
	TEST_CHECK(wait_operation_pending() == 0 && waiter_usage(&account, 0));
	for(uint32_t i = 0; i < 3; i++) TEST_CHECK(source_clean(&sources[i]));
	resource_account_release(&account);
	return true;
}

static bool test_owned_release_fallback(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	waitset_core_t core;
	waitset_core_registration_t *slots[1];
	synthetic_source_t source;
	TEST_CHECK(source_init(&source, false));
	waitset_core_registration_t registration = {51, &source_ops, &source};
	TEST_CHECK(waitset_core_init(&core, slots, 1) == 0);
	TEST_CHECK(waitset_core_add(&core, &registration) == 0);
	uint32_t owner_releases = 0;
	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_core_wait_begin_owned(&core, &account, &owner_releases,
		owner_release, &wait) == 0);
	wait_operation_t *active = waitset_core_active_operation_get(&core);
	TEST_CHECK(active == waitset_core_wait_operation(wait));
	wait_operation_put(active);
	TEST_CHECK(wait_operation_complete(waitset_core_wait_operation(wait),
		WAIT_RESULT_THREAD_DEATH, 0));
	drain_wait_operations();
	TEST_CHECK(source.armed == NULL);
	/* Model scheduler ownership of a syscall frame that will never return. */
	wait_operation_put(waitset_core_wait_operation(wait));
	drain_wait_operations();
	TEST_CHECK(owner_releases == 1 && core.active == 0
		&& core.active_wait == NULL && waiter_usage(&account, 0));
	TEST_CHECK(waitset_core_active_operation_get(&core) == NULL);
	TEST_CHECK(source_clean(&source));
	resource_account_release(&account);
	return true;
}

bool waitset_core_test(void) {
	allocations = 0;
	frees = 0;
	fail_allocation = false;
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
	});
	TEST_CHECK(test_registration_mutation());
	TEST_CHECK(test_ready_before_arm_and_active_exclusion());
	TEST_CHECK(test_signal_and_external_terminal_cleanup());
	TEST_CHECK(test_concurrent_sources_and_stale_end());
	TEST_CHECK(test_arm_failure_and_resource_failures());
	TEST_CHECK(test_more_and_cursor_commit());
	TEST_CHECK(test_owned_release_fallback());
	drain_wait_operations();
	TEST_CHECK(wait_operation_pending() == 0 && allocations == frees);
	wait_operation_set_test_backend(NULL);
	return true;
}
