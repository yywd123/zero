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
	resource_account_t *left;
	resource_account_t *right;
	volatile uint32_t *failures;
} transfer_worker_context_t;

typedef struct {
	resource_account_t account;
	uint32_t releases;
} test_account_t;

static void test_account_release(resource_account_t *account);

static bool account_usage_is(resource_account_t *account, uint64_t expected) {
	uint64_t usage;
	return resource_account_read(account, 0, &usage, NULL) == 0
		&& usage == expected;
}

static bool hierarchical_account_test(void) {
	uint64_t root_quotas[RESOURCE_ACCOUNT_MAX_CATEGORIES];
	uint64_t child_quotas[RESOURCE_ACCOUNT_MAX_CATEGORIES];
	uint64_t sibling_quotas[RESOURCE_ACCOUNT_MAX_CATEGORIES];
	for(size_t category = 0; category < RESOURCE_ACCOUNT_MAX_CATEGORIES;
			category++) {
		root_quotas[category] = category == 0 ? 10 : 3;
		child_quotas[category] = category == 0 ? 8 : 3;
		sibling_quotas[category] = category == 0 ? 8 : 3;
	}
	test_account_t root = {0};
	test_account_t child = {0};
	test_account_t sibling = {0};
	TEST_CHECK(resource_account_init(&root.account, root_quotas,
		RESOURCE_ACCOUNT_MAX_CATEGORIES,
		test_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&child.account, &root.account,
		child_quotas, RESOURCE_ACCOUNT_MAX_CATEGORIES,
		test_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&sibling.account, &root.account,
		sibling_quotas, RESOURCE_ACCOUNT_MAX_CATEGORIES,
		test_account_release) == 0);
	TEST_CHECK(child.account.depth == 1 && sibling.account.depth == 1);

	TEST_CHECK(resource_account_charge(&child.account, 0, 7) == 0);
	TEST_CHECK(resource_account_charge(&sibling.account, 0, 4) == -EDQUOT);
	uint64_t usage;
	TEST_CHECK(resource_account_read(&sibling.account, 0, &usage, NULL) == 0
		&& usage == 0);
	TEST_CHECK(resource_account_read(&root.account, 0, &usage, NULL) == 0
		&& usage == 7);
	TEST_CHECK(resource_account_debit(&child.account, 0, 3) == 0);
	TEST_CHECK(resource_account_charge(&sibling.account, 0, 4) == 0);
	TEST_CHECK(resource_account_read(&root.account, 0, &usage, NULL) == 0
		&& usage == 8);

	/* Factory and runtime categories all use the same ancestor rollback. */
	for(size_t category = 1; category < RESOURCE_ACCOUNT_MAX_CATEGORIES;
			category++) {
		TEST_CHECK(resource_account_charge(&child.account, category, 3) == 0);
		TEST_CHECK(resource_account_charge(&sibling.account, category, 1)
			== -EDQUOT);
		TEST_CHECK(resource_account_read(&sibling.account, category, &usage, NULL)
			== 0 && usage == 0);
		TEST_CHECK(resource_account_debit(&child.account, category, 3) == 0);
	}
	TEST_CHECK(resource_account_debit(&child.account, 0, 4) == 0);
	TEST_CHECK(resource_account_debit(&sibling.account, 0, 4) == 0);

	resource_account_release(&child.account);
	resource_account_release(&sibling.account);
	TEST_CHECK(child.releases == 1 && sibling.releases == 1);
	resource_account_release(&root.account);
	TEST_CHECK(root.releases == 1);
	return true;
}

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

static void *transfer_worker(void *argument) {
	transfer_worker_context_t *context = argument;
	for(size_t attempt = 0; attempt < ACCOUNT_ATTEMPTS; attempt++) {
		resource_account_t *source = attempt & 1 ? context->left : context->right;
		resource_account_t *target = attempt & 1 ? context->right : context->left;
		int ret = resource_account_transfer(0, 1, source, target);
		if(ret != 0 && ret != -EDQUOT && ret != -ERANGE)
			atomic_fetch_add(context->failures, 1, ATOMIC_RELAXED);
		uint64_t left_usage;
		uint64_t right_usage;
		if(resource_account_read(context->left, 0, &left_usage, NULL) != 0
				|| resource_account_read(context->right, 0, &right_usage, NULL)
					!= 0
				|| left_usage > 10 || right_usage > 5)
			atomic_fetch_add(context->failures, 1, ATOMIC_RELAXED);
	}
	return NULL;
}

static bool transfer_test(void) {
	const uint64_t root_quota[] = {10};
	const uint64_t child_quota[] = {10};
	test_account_t root = {0};
	test_account_t left = {0};
	test_account_t right = {0};
	TEST_CHECK(resource_account_init(&root.account, root_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&left.account, &root.account,
		child_quota, 1, test_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&right.account, &root.account,
		child_quota, 1, test_account_release) == 0);
	TEST_CHECK(resource_account_charge(&left.account, 0, 10) == 0);
	TEST_CHECK(resource_account_transfer(0, 10, &left.account,
		&left.account) == 0);
	TEST_CHECK(resource_account_transfer(0, 10, &left.account,
		&right.account) == 0);
	uint64_t usage;
	TEST_CHECK(resource_account_read(&root.account, 0, &usage, NULL) == 0
		&& usage == 10);
	TEST_CHECK(resource_account_read(&left.account, 0, &usage, NULL) == 0
		&& usage == 0);
	TEST_CHECK(resource_account_read(&right.account, 0, &usage, NULL) == 0
		&& usage == 10);

	test_account_t other = {0};
	const uint64_t other_quota[] = {5};
	TEST_CHECK(resource_account_init(&other.account, other_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_charge(&other.account, 0, 5) == 0);
	TEST_CHECK(resource_account_transfer(0, 1, &right.account,
		&other.account) == -EDQUOT);
	TEST_CHECK(resource_account_read(&right.account, 0, &usage, NULL) == 0
		&& usage == 10);
	TEST_CHECK(resource_account_read(&other.account, 0, &usage, NULL) == 0
		&& usage == 5);

	TEST_CHECK(resource_account_debit(&right.account, 0, 5) == 0);
	TEST_CHECK(resource_account_debit(&other.account, 0, 5) == 0);
	pthread_t threads[ACCOUNT_WORKERS];
	transfer_worker_context_t context = {
		.left = &right.account,
		.right = &other.account,
	};
	volatile uint32_t failures = 0;
	context.failures = &failures;
	for(size_t i = 0; i < TEST_ARRAY_SIZE(threads); i++)
		TEST_CHECK(pthread_create(&threads[i], NULL, transfer_worker,
			&context) == 0);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(threads); i++)
		TEST_CHECK(pthread_join(threads[i], NULL) == 0);
	TEST_CHECK(atomic_load(&failures, ATOMIC_RELAXED) == 0);
	uint64_t left_usage;
	uint64_t right_usage;
	TEST_CHECK(resource_account_read(&right.account, 0, &left_usage, NULL) == 0);
	TEST_CHECK(resource_account_read(&other.account, 0, &right_usage, NULL) == 0);
	TEST_CHECK(left_usage <= 10 && right_usage <= 5
		&& left_usage + right_usage == 5);

	TEST_CHECK(resource_account_debit(&right.account, 0, left_usage) == 0);
	TEST_CHECK(resource_account_debit(&other.account, 0, right_usage) == 0);
	resource_account_release(&left.account);
	resource_account_release(&right.account);
	resource_account_release(&root.account);
	resource_account_release(&other.account);
	TEST_CHECK(root.releases == 1 && left.releases == 1 && right.releases == 1
		&& other.releases == 1);
	return true;
}

static bool transfer_ticket_test(void) {
	const uint64_t root_quota[] = {10};
	const uint64_t child_quota[] = {8};
	test_account_t root = {0};
	test_account_t source = {0};
	test_account_t target = {0};
	TEST_CHECK(resource_account_init(&root.account, root_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&source.account, &root.account,
		child_quota, 1, test_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&target.account, &root.account,
		child_quota, 1, test_account_release) == 0);
	TEST_CHECK(resource_account_charge(&source.account, 0, 7) == 0);

	resource_account_transfer_ticket_t ticket = {0};
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 8,
		&root.account, &target.account) == -ERANGE);
	TEST_CHECK(account_usage_is(&root.account, 7));
	TEST_CHECK(account_usage_is(&target.account, 0));
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 4,
		&source.account, &target.account) == 0);
	TEST_CHECK(account_usage_is(&root.account, 7));
	TEST_CHECK(account_usage_is(&source.account, 7));
	TEST_CHECK(account_usage_is(&target.account, 4));
	TEST_CHECK(resource_account_debit(&source.account, 0, 4) == -ERANGE);
	TEST_CHECK(resource_account_debit(&root.account, 0, 4) == -ERANGE);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1,
		&source.account, &target.account) == -EINVAL);
	resource_account_transfer_abort(&ticket);
	TEST_CHECK(account_usage_is(&root.account, 7));
	TEST_CHECK(account_usage_is(&source.account, 7));
	TEST_CHECK(account_usage_is(&target.account, 0));

	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 7,
		&source.account, &target.account) == 0);
	resource_account_transfer_commit(&ticket);
	TEST_CHECK(account_usage_is(&root.account, 7));
	TEST_CHECK(account_usage_is(&source.account, 0));
	TEST_CHECK(account_usage_is(&target.account, 7));

	/* A NULL source creates accounted usage; abort removes only its reservation. */
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1, NULL,
		&target.account) == 0);
	TEST_CHECK(account_usage_is(&root.account, 8));
	TEST_CHECK(account_usage_is(&target.account, 8));
	resource_account_transfer_abort(&ticket);
	TEST_CHECK(account_usage_is(&root.account, 7));
	TEST_CHECK(account_usage_is(&target.account, 7));
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1, NULL,
		&target.account) == 0);
	resource_account_transfer_commit(&ticket);
	TEST_CHECK(account_usage_is(&root.account, 8));
	TEST_CHECK(account_usage_is(&target.account, 8));

	/* A NULL target removes accounted usage only at commit. */
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 3,
		&target.account, NULL) == 0);
	TEST_CHECK(account_usage_is(&root.account, 8));
	TEST_CHECK(account_usage_is(&target.account, 8));
	resource_account_transfer_commit(&ticket);
	TEST_CHECK(account_usage_is(&root.account, 5));
	TEST_CHECK(account_usage_is(&target.account, 5));

	test_account_t full = {0};
	const uint64_t full_quota[] = {1};
	TEST_CHECK(resource_account_init(&full.account, full_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_charge(&full.account, 0, 1) == 0);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1,
		&target.account, &full.account) == -EDQUOT);
	TEST_CHECK(account_usage_is(&target.account, 5));
	TEST_CHECK(account_usage_is(&full.account, 1));
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 6,
		&target.account, NULL) == -ERANGE);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 1, 1,
		&target.account, NULL) == -EINVAL);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1, NULL, NULL)
		== -EINVAL);
	TEST_CHECK(resource_account_transfer_prepare(NULL, 0, 1,
		&target.account, NULL) == -EINVAL);

	TEST_CHECK(resource_account_debit(&target.account, 0, 5) == 0);
	TEST_CHECK(resource_account_debit(&full.account, 0, 1) == 0);
	resource_account_release(&source.account);
	resource_account_release(&target.account);
	resource_account_release(&root.account);
	resource_account_release(&full.account);
	TEST_CHECK(root.releases == 1 && source.releases == 1
		&& target.releases == 1 && full.releases == 1);

	/* Deferred settlement keeps endpoint references until explicit finish. */
	test_account_t held_source = {0};
	test_account_t held_target = {0};
	const uint64_t held_quota[] = {1};
	TEST_CHECK(resource_account_init(&held_source.account, held_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_init(&held_target.account, held_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_charge(&held_source.account, 0, 1) == 0);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1,
		&held_source.account, &held_target.account) == 0);
	resource_account_release(&held_source.account);
	resource_account_release(&held_target.account);
	TEST_CHECK(held_source.releases == 0 && held_target.releases == 0);
	resource_account_transfer_abort_deferred(&ticket);
	TEST_CHECK(ticket.state
		== RESOURCE_ACCOUNT_TRANSFER_ABORT_PENDING_FINISH
		&& account_usage_is(&held_source.account, 1)
		&& account_usage_is(&held_target.account, 0)
		&& held_source.releases == 0 && held_target.releases == 0);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1,
		&held_source.account, &held_target.account) == -EINVAL);
	resource_account_transfer_finish(&ticket);
	TEST_CHECK(held_source.releases == 1 && held_target.releases == 1);

	test_account_t committed_source = {0};
	test_account_t committed_target = {0};
	TEST_CHECK(resource_account_init(&committed_source.account, held_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_init(&committed_target.account, held_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_charge(&committed_source.account, 0, 1) == 0);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1,
		&committed_source.account, &committed_target.account) == 0);
	resource_account_release(&committed_source.account);
	resource_account_release(&committed_target.account);
	resource_account_transfer_commit_deferred(&ticket);
	TEST_CHECK(ticket.state
		== RESOURCE_ACCOUNT_TRANSFER_COMMIT_PENDING_FINISH
		&& account_usage_is(&committed_source.account, 0)
		&& account_usage_is(&committed_target.account, 1)
		&& committed_source.releases == 0 && committed_target.releases == 0);
	resource_account_transfer_finish(&ticket);
	TEST_CHECK(committed_source.releases == 1 && committed_target.releases == 1);

	test_account_t same = {0};
	TEST_CHECK(resource_account_init(&same.account, held_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_charge(&same.account, 0, 1) == 0);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1,
		&same.account, &same.account) == 0);
	TEST_CHECK(resource_account_debit(&same.account, 0, 1) == -ERANGE);
	resource_account_transfer_abort_deferred(&ticket);
	TEST_CHECK(account_usage_is(&same.account, 1));
	resource_account_transfer_finish(&ticket);
	TEST_CHECK(resource_account_debit(&same.account, 0, 1) == 0);
	resource_account_release(&same.account);
	TEST_CHECK(same.releases == 1);

	test_account_t created = {0};
	TEST_CHECK(resource_account_init(&created.account, held_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1, NULL,
		&created.account) == 0);
	resource_account_release(&created.account);
	resource_account_transfer_abort_deferred(&ticket);
	TEST_CHECK(account_usage_is(&created.account, 0) && created.releases == 0);
	resource_account_transfer_finish(&ticket);
	TEST_CHECK(created.releases == 1);

	test_account_t removed = {0};
	TEST_CHECK(resource_account_init(&removed.account, held_quota, 1,
		test_account_release) == 0);
	TEST_CHECK(resource_account_charge(&removed.account, 0, 1) == 0);
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1,
		&removed.account, NULL) == 0);
	resource_account_release(&removed.account);
	resource_account_transfer_commit_deferred(&ticket);
	TEST_CHECK(account_usage_is(&removed.account, 0) && removed.releases == 0);
	resource_account_transfer_finish(&ticket);
	TEST_CHECK(removed.releases == 1);
	return true;
}

static bool transfer_ticket_depth_test(void) {
	const uint64_t quota[] = {1};
	test_account_t accounts[RESOURCE_ACCOUNT_MAX_DEPTH] = {0};
	TEST_CHECK(resource_account_init(&accounts[0].account, quota, 1,
		test_account_release) == 0);
	for(size_t i = 1; i < TEST_ARRAY_SIZE(accounts); i++)
		TEST_CHECK(resource_account_init_child(&accounts[i].account,
			&accounts[i - 1].account, quota, 1, test_account_release) == 0);
	test_account_t too_deep = {0};
	TEST_CHECK(resource_account_init_child(&too_deep.account,
		&accounts[RESOURCE_ACCOUNT_MAX_DEPTH - 1].account, quota, 1,
		test_account_release) == -EDEPTH);
	TEST_CHECK(resource_account_charge(
		&accounts[RESOURCE_ACCOUNT_MAX_DEPTH - 1].account, 0, 1) == 0);
	resource_account_transfer_ticket_t ticket = {0};
	TEST_CHECK(resource_account_transfer_prepare(&ticket, 0, 1,
		&accounts[RESOURCE_ACCOUNT_MAX_DEPTH - 1].account, NULL) == 0);
	resource_account_transfer_abort(&ticket);
	TEST_CHECK(account_usage_is(
		&accounts[RESOURCE_ACCOUNT_MAX_DEPTH - 1].account, 1));
	TEST_CHECK(resource_account_debit(
		&accounts[RESOURCE_ACCOUNT_MAX_DEPTH - 1].account, 0, 1) == 0);
	for(size_t i = TEST_ARRAY_SIZE(accounts); i != 0; i--)
		resource_account_release(&accounts[i - 1].account);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(accounts); i++)
		TEST_CHECK(accounts[i].releases == 1);
	return true;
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
	TEST_CHECK(hierarchical_account_test());
	TEST_CHECK(transfer_test());
	TEST_CHECK(transfer_ticket_test());
	TEST_CHECK(transfer_ticket_depth_test());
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
