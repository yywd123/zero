#include <kernel/resource_domain.h>
#include <stdlib.h>

#include "test.h"

static void fill_quotas(uint64_t quotas[RESOURCE_CATEGORY_COUNT],
		uint64_t value) {
	for(size_t category = 0; category < RESOURCE_CATEGORY_COUNT; category++)
		quotas[category] = value;
}

bool resource_domain_test(void) {
	resource_domain_set_test_backend(&(resource_domain_test_backend_t) {
		.allocate = malloc,
		.free = free,
	});
	resource_domain_t *root = NULL;
	TEST_CHECK(resource_domain_create_root(&root) == 0);
	TEST_CHECK(root->object.type == KOBJECT_TYPE_RESOURCE_DOMAIN);
	TEST_CHECK(root->identity != 0 && root->account.depth == 0);

	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	fill_quotas(quotas, 8);
	resource_domain_t *left = NULL;
	resource_domain_t *right = NULL;
	TEST_CHECK(resource_domain_create_child(root, quotas, 1, &left) == 0);
	TEST_CHECK(resource_domain_create_child(root, quotas, 2, &right) == 0);
	TEST_CHECK(left->identity != right->identity && left->account.depth == 1);

	/* Lower the common ancestor to exercise sibling contention. */
	root->account.quotas[RESOURCE_PROCESSES] = 8;
	TEST_CHECK(resource_account_charge(&left->account, RESOURCE_PROCESSES, 6)
		== 0);
	TEST_CHECK(resource_account_charge(&right->account, RESOURCE_PROCESSES, 3)
		== -EDQUOT);
	uint64_t usage;
	TEST_CHECK(resource_account_read(&root->account, RESOURCE_PROCESSES,
		&usage, NULL) == 0 && usage == 6);
	TEST_CHECK(resource_account_debit(&left->account, RESOURCE_PROCESSES, 6)
		== 0);

	uint64_t excessive[RESOURCE_CATEGORY_COUNT];
	fill_quotas(excessive, 9);
	resource_domain_t *rejected = NULL;
	TEST_CHECK(resource_domain_create_child(left, excessive, 0, &rejected)
		== -EPERM);
	TEST_CHECK(rejected == NULL);
	TEST_CHECK(resource_account_read(&left->account, RESOURCE_CHILD_DOMAINS,
		&usage, NULL) == 0 && usage == 0);

	kobject_put(&left->object);
	kobject_put(&right->object);
	kobject_put(&root->object);
	resource_domain_set_test_backend(NULL);
	return true;
}
