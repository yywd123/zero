#include <pthread.h>
#include <stdlib.h>

#include <kernel/resource_domain.h>
#include <kernel/wait.h>
#include <kernel/wait_operation.h>

#include "test.h"

typedef struct test_operation {
	wait_operation_t operation;
	uint32_t *releases;
} test_operation_t;

typedef struct winner_argument {
	wait_operation_t *operation;
	wait_result_t result;
	int32_t detail;
	uint32_t *start;
	bool won;
} winner_argument_t;

typedef struct test_participant {
	wait_operation_participant_t participant;
	uint32_t detach_calls;
	bool settle_on_detach;
} test_participant_t;

static void *test_allocate(size_t size) {
	return calloc(1, size);
}

static void test_free(void *allocation) {
	free(allocation);
}

static void test_account_release(resource_account_t *account) {
	(void)account;
}

static void test_release(wait_operation_t *operation) {
	test_operation_t *test = container_of(operation, test_operation_t,
		operation);
	(*test->releases)++;
}

static void *winner_worker(void *opaque) {
	winner_argument_t *argument = opaque;
	while(!atomic_load(argument->start, ATOMIC_ACQUIRE)) { }
	argument->won = wait_operation_complete(argument->operation,
		argument->result, argument->detail);
	return NULL;
}

static void test_participant_detach(
		wait_operation_participant_t *participant) {
	test_participant_t *test = container_of(participant, test_participant_t,
		participant);
	test->detach_calls++;
	if(test->settle_on_detach)
		(void)wait_operation_participant_settle(participant);
}

static bool account_init(resource_account_t *account, uint64_t waiter_quota) {
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = UINT64_MAX;
	quotas[RESOURCE_WAITERS] = waiter_quota;
	return resource_account_init(account, quotas, RESOURCE_CATEGORY_COUNT,
		test_account_release) == 0;
}

static bool operation_create(resource_account_t *account, uint32_t *releases,
		test_operation_t **out_operation) {
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(account, sizeof(test_operation_t),
		test_release, &base);
	if(ret != 0) return false;
	test_operation_t *operation = container_of(base, test_operation_t,
		operation);
	operation->releases = releases;
	*out_operation = operation;
	return true;
}

static bool test_terminal_winner_and_detail(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	uint32_t releases = 0;
	test_operation_t *test;
	TEST_CHECK(operation_create(&account, &releases, &test));
	uint32_t start = 0;
	winner_argument_t arguments[] = {
		{&test->operation, WAIT_RESULT_REVOKED, -ESTALE, &start, false},
		{&test->operation, WAIT_RESULT_TIMEOUT, 77, &start, false},
	};
	pthread_t workers[TEST_ARRAY_SIZE(arguments)];
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); i++)
		TEST_CHECK(pthread_create(&workers[i], NULL, winner_worker,
			&arguments[i]) == 0);
	atomic_store(&start, 1, ATOMIC_RELEASE);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); i++)
		TEST_CHECK(pthread_join(workers[i], NULL) == 0);
	TEST_CHECK(arguments[0].won != arguments[1].won);
	int32_t detail = 0;
	wait_result_t result = wait_operation_result(&test->operation, &detail);
	const winner_argument_t *winner = arguments[0].won
		? &arguments[0] : &arguments[1];
	TEST_CHECK(result == winner->result && detail == winner->detail);
	wait_operation_put(&test->operation);
	TEST_CHECK(releases == 0);
	wait_operation_reap(8);
	TEST_CHECK(releases == 1);
	resource_account_release(&account);
	return true;
}

static bool test_completion_before_block_and_release_once(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	uint32_t releases = 0;
	test_operation_t *test;
	TEST_CHECK(operation_create(&account, &releases, &test));
	TEST_CHECK(wait_operation_complete(&test->operation,
		WAIT_RESULT_CONDITION, 123));
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(&test->operation, &detail)
		== WAIT_RESULT_CONDITION && detail == 123);
	TEST_CHECK(!wait_operation_complete(&test->operation,
		WAIT_RESULT_TIMEOUT, 0));
	wait_operation_put(&test->operation);
	wait_operation_reap(8);
	wait_operation_reap(8);
	TEST_CHECK(releases == 1);
	resource_account_release(&account);
	return true;
}

static bool test_participant_callback_vs_detach(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	uint32_t releases = 0;
	test_operation_t *test;
	TEST_CHECK(operation_create(&account, &releases, &test));
	test_participant_t callback = {.settle_on_detach = false};
	test_participant_t deferred = {.settle_on_detach = true};
	TEST_CHECK(wait_operation_participant_attach(&test->operation,
		&callback.participant, test_participant_detach) == 0);
	TEST_CHECK(wait_operation_participant_attach(&test->operation,
		&deferred.participant, test_participant_detach) == 0);
	TEST_CHECK(wait_operation_participant_settle(&callback.participant));
	TEST_CHECK(!wait_operation_participant_settle(&callback.participant));
	TEST_CHECK(wait_operation_complete(&test->operation,
		WAIT_RESULT_CONDITION, 0));
	wait_operation_put(&test->operation);
	wait_operation_reap(8);
	TEST_CHECK(callback.detach_calls == 0);
	TEST_CHECK(deferred.detach_calls == 1);
	TEST_CHECK(releases == 1);
	resource_account_release(&account);
	return true;
}

static bool test_deferred_put_and_attach_failure_unwind(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	uint32_t releases = 0;
	test_operation_t *test;
	TEST_CHECK(operation_create(&account, &releases, &test));
	TEST_CHECK(wait_operation_get(&test->operation));
	wait_operation_defer_association_put(&test->operation);
	wait_operation_put(&test->operation);
	TEST_CHECK(releases == 0);
	wait_operation_reap(8);
	TEST_CHECK(releases == 1);

	test_operation_t *quota_failure = NULL;
	wait_operation_t *base = NULL;
	TEST_CHECK(wait_operation_create(&account, sizeof(test_operation_t),
		test_release, &base) == 0);
	quota_failure = container_of(base, test_operation_t, operation);
	quota_failure->releases = &releases;
	wait_operation_t *rejected = NULL;
	TEST_CHECK(wait_operation_create(&account, sizeof(test_operation_t),
		test_release, &rejected) == -EDQUOT);
	TEST_CHECK(rejected == NULL);
	test_participant_t participant = {0};
	TEST_CHECK(wait_operation_complete(&quota_failure->operation,
		WAIT_RESULT_TIMEOUT, 0));
	TEST_CHECK(wait_operation_participant_attach(&quota_failure->operation,
		&participant.participant, test_participant_detach) == -EALREADY);
	TEST_CHECK(participant.participant.operation == NULL);
	wait_operation_put(&quota_failure->operation);
	wait_operation_reap(8);
	TEST_CHECK(releases == 2);
	resource_account_release(&account);
	return true;
}

static test_operation_t *handoff_operation;
static uint32_t handoff_fires;

static void handoff_producer(void) {
	if(handoff_fires == 0) {
		handoff_fires = 1;
		wait_operation_defer_association_put(&handoff_operation->operation);
	}
}

static bool test_association_handoff_race(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	uint32_t releases = 0;
	test_operation_t *test;
	TEST_CHECK(operation_create(&account, &releases, &test));
	handoff_operation = test;
	handoff_fires = 0;
	TEST_CHECK(wait_operation_get(&test->operation));
	TEST_CHECK(wait_operation_get(&test->operation));
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
		.reap_handoff_hook = handoff_producer,
	});
	wait_operation_defer_association_put(&test->operation);
	wait_operation_reap(16);
	TEST_CHECK(handoff_fires == 1);
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
	});
	TEST_CHECK(releases == 0);
	wait_operation_put(&test->operation);
	wait_operation_reap(16);
	TEST_CHECK(releases == 1);
	TEST_CHECK(wait_operation_pending() == 0);
	resource_account_release(&account);
	return true;
}

static bool test_token_operation_unlink_handoff(void) {
	resource_account_t account;
	TEST_CHECK(account_init(&account, 1));
	uint32_t releases = 0;
	test_operation_t *test;
	TEST_CHECK(operation_create(&account, &releases, &test));
	wait_token_t token;
	wait_token_init(&token);
	TEST_CHECK(wait_token_bind(&token) == 0);
	TEST_CHECK(wait_token_link_operation(&token, &test->operation) == 0);
	atomic_store(&token.operation_readers, 1, ATOMIC_RELEASE);
	TEST_CHECK(!wait_token_unlink_operation(&token, &test->operation));
	TEST_CHECK(atomic_load(&token.operation, ATOMIC_ACQUIRE) == 0);
	TEST_CHECK(atomic_load(&token.operation_release_pending, ATOMIC_ACQUIRE)
		== (uintptr_t)&test->operation);
	TEST_CHECK(wait_token_link_operation(&token, &test->operation) == -EBUSY);
	atomic_store(&token.operation_readers, 0, ATOMIC_RELEASE);
	TEST_CHECK(wait_token_unlink_operation(&token, &test->operation));
	TEST_CHECK(!wait_token_unlink_operation(&token, &test->operation));
	wait_operation_put(&test->operation);
	wait_operation_reap(8);
	TEST_CHECK(releases == 1);
	resource_account_release(&account);
	return true;
}

bool wait_operation_test(void) {
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
	});
	TEST_CHECK(test_terminal_winner_and_detail());
	TEST_CHECK(test_completion_before_block_and_release_once());
	TEST_CHECK(test_participant_callback_vs_detach());
	TEST_CHECK(test_deferred_put_and_attach_failure_unwind());
	TEST_CHECK(test_association_handoff_race());
	TEST_CHECK(test_token_operation_unlink_handoff());
	wait_operation_set_test_backend(NULL);
	return true;
}
