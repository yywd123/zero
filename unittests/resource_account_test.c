#include <pthread.h>
#include <stdint.h>

#include <kernel/resource_account.h>
#include <utils/atomic.h>

#include "test.h"

#define ACCOUNT_WORKERS 8
#define ACCOUNT_ATTEMPTS 20000
#define ACCOUNT_QUOTA 100000

typedef struct {
	resource_account_t *account;
	volatile uint32_t *successes;
	volatile uint32_t *failures;
} account_worker_context_t;

typedef struct {
	resource_account_t account;
	uint32_t releases;
} test_account_t;

static void test_account_release(resource_account_t *account) {
	test_account_t *test_account = container_of(account, test_account_t, account);
	++test_account->releases;
}

static void *charge_worker(void *argument) {
	account_worker_context_t *context = argument;
	for(size_t attempt = 0; attempt < ACCOUNT_ATTEMPTS; ++attempt) {
		int result = resource_account_charge(context->account, 0, 1);
		if(result == 0)
			atomic_fetch_add(context->successes, 1, ATOMIC_RELAXED);
		else if(result != -EDQUOT)
			atomic_fetch_add(context->failures, 1, ATOMIC_RELAXED);
	}
	resource_account_release(context->account);
	return NULL;
}

static void *debit_worker(void *argument) {
	account_worker_context_t *context = argument;
	for(size_t debit = 0; debit < ACCOUNT_QUOTA / ACCOUNT_WORKERS; ++debit) {
		if(resource_account_debit(context->account, 0, 1) != 0)
			atomic_fetch_add(context->failures, 1, ATOMIC_RELAXED);
	}
	resource_account_release(context->account);
	return NULL;
}

static bool run_workers(resource_account_t *account,
	void *(*worker)(void *), volatile uint32_t *successes,
	volatile uint32_t *failures) {
	pthread_t threads[ACCOUNT_WORKERS];
	account_worker_context_t contexts[ACCOUNT_WORKERS];
	for(size_t index = 0; index < TEST_ARRAY_SIZE(threads); ++index) {
		TEST_CHECK(resource_account_try_get(account));
		contexts[index] = (account_worker_context_t){
			.account = account,
			.successes = successes,
			.failures = failures,
		};
		TEST_CHECK(pthread_create(&threads[index], NULL, worker,
			&contexts[index]) == 0);
	}
	for(size_t index = 0; index < TEST_ARRAY_SIZE(threads); ++index)
		TEST_CHECK(pthread_join(threads[index], NULL) == 0);
	return true;
}

bool resource_account_test(void) {
	const uint64_t quotas[] = {10, UINT64_MAX, 0};
	test_account_t test_account = {0};
	resource_account_t *account = &test_account.account;
	TEST_CHECK(resource_account_init(account, quotas, TEST_ARRAY_SIZE(quotas),
		test_account_release) == 0);

	uint64_t usage;
	uint64_t quota;
	TEST_CHECK(resource_account_read(account, 0, &usage, &quota) == 0);
	TEST_CHECK(usage == 0 && quota == 10);
	TEST_CHECK(resource_account_charge(account, 0, 7) == 0);
	TEST_CHECK(resource_account_charge(account, 0, 4) == -EDQUOT);
	TEST_CHECK(resource_account_charge(account, 0, 3) == 0);
	TEST_CHECK(resource_account_debit(account, 0, 11) == -ERANGE);
	TEST_CHECK(resource_account_debit(account, 0, 6) == 0);
	TEST_CHECK(resource_account_read(account, 0, &usage, NULL) == 0);
	TEST_CHECK(usage == 4);

	TEST_CHECK(resource_account_charge(account, 1, UINT64_MAX) == 0);
	TEST_CHECK(resource_account_charge(account, 1, 1) == -EOVERFLOW);
	TEST_CHECK(resource_account_charge(account, 2, 1) == -EDQUOT);
	TEST_CHECK(resource_account_charge(account, 3, 1) == -EINVAL);
	TEST_CHECK(resource_account_debit(account, 3, 1) == -EINVAL);
	TEST_CHECK(resource_account_read(account, 0, NULL, NULL) == -EINVAL);
	resource_account_release(account);
	TEST_CHECK(test_account.releases == 1);

	TEST_CHECK(resource_account_init(NULL, quotas, 1, test_account_release)
		== -EINVAL);
	TEST_CHECK(resource_account_init(account, NULL, 1, test_account_release)
		== -EINVAL);
	TEST_CHECK(resource_account_init(account, quotas, 0, test_account_release)
		== -EINVAL);
	TEST_CHECK(resource_account_init(account, quotas,
		RESOURCE_ACCOUNT_MAX_CATEGORIES + 1, test_account_release) == -EINVAL);
	TEST_CHECK(resource_account_init(account, quotas, 1, NULL) == -EINVAL);

	test_account = (test_account_t){0};
	account = &test_account.account;
	TEST_CHECK(resource_account_init(account, quotas, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_try_get(account));
	resource_account_release(account);
	TEST_CHECK(test_account.releases == 0);
	TEST_CHECK(resource_account_charge(account, 0, 1) == 0);
	resource_account_release(account);
	TEST_CHECK(test_account.releases == 1);

	const uint64_t concurrent_quota[] = {ACCOUNT_QUOTA};
	test_account = (test_account_t){0};
	account = &test_account.account;
	TEST_CHECK(resource_account_init(account, concurrent_quota, 1,
		test_account_release) == 0);
	volatile uint32_t successes = 0;
	volatile uint32_t failures = 0;
	TEST_CHECK(run_workers(account, charge_worker, &successes, &failures));
	TEST_CHECK(atomic_load(&failures, ATOMIC_RELAXED) == 0);
	TEST_CHECK(atomic_load(&successes, ATOMIC_RELAXED) == ACCOUNT_QUOTA);
	TEST_CHECK(resource_account_read(account, 0, &usage, NULL) == 0);
	TEST_CHECK(usage == ACCOUNT_QUOTA);

	/* Worker references keep the account alive independently of its creator. */
	TEST_CHECK(run_workers(account, debit_worker, NULL, &failures));
	TEST_CHECK(atomic_load(&failures, ATOMIC_RELAXED) == 0);
	TEST_CHECK(resource_account_read(account, 0, &usage, NULL) == 0);
	TEST_CHECK(usage == 0);
	resource_account_release(account);
	TEST_CHECK(test_account.releases == 1);
	return true;
}
