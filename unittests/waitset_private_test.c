#include <pthread.h>
#include <stdlib.h>

#include <kernel/resource_domain.h>
#include <kernel/waitset_private.h>

#include "test.h"

typedef struct private_test_account {
	resource_account_t account;
	size_t releases;
} private_test_account_t;

typedef struct private_test_process {
	process_t process;
	size_t releases;
} private_test_process_t;

static size_t allocations;
static size_t frees;
static size_t fail_after = SIZE_MAX;
static pthread_mutex_t endpoint_lock = PTHREAD_MUTEX_INITIALIZER;

extern void *capability_host_allocate(size_t size);
extern void capability_host_free(void *allocation);
extern void capability_host_lock(void);
extern void capability_host_unlock(void);

static void *test_allocate(size_t size) {
	if(allocations >= fail_after) return NULL;
	void *allocation = calloc(1, size);
	if(allocation) allocations++;
	return allocation;
}

static void test_free(void *allocation) {
	if(allocation) frees++;
	free(allocation);
}

static void test_lock(void) {
	if(pthread_mutex_lock(&endpoint_lock) != 0) abort();
}

static void test_unlock(void) {
	if(pthread_mutex_unlock(&endpoint_lock) != 0) abort();
}

static void account_release(resource_account_t *base) {
	private_test_account_t *account = container_of(base,
		private_test_account_t, account);
	account->releases++;
}

static bool account_init(private_test_account_t *account,
		uint64_t waiter_quota) {
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = UINT64_MAX;
	quotas[RESOURCE_WAITERS] = waiter_quota;
	*account = (private_test_account_t){0};
	return resource_account_init(&account->account, quotas,
		RESOURCE_CATEGORY_COUNT, account_release) == 0;
}

static uint64_t waiter_usage(resource_account_t *account) {
	uint64_t usage = UINT64_MAX;
	if(resource_account_read(account, RESOURCE_WAITERS, &usage, NULL) != 0)
		abort();
	return usage;
}

static void process_release(kobject_t *base) {
	private_test_process_t *process = container_of(base,
		private_test_process_t, process.object);
	process->releases++;
}

static void process_init(private_test_process_t *target, bool exited) {
	*target = (private_test_process_t){0};
	kobject_init(&target->process.object, KOBJECT_TYPE_PROCESS, process_release);
	ranked_spinlock_init(&target->process.wait_lock, LOCK_RANK_WAIT_QUEUE,
		"waitset.private.process.wait");
	list_init(&target->process.waiters);
	process_state_store(&target->process,
		exited ? PROCESS_DEAD : PROCESS_ACTIVE);
}

static void drain_operations(void) {
	for(uint32_t pass = 0; pass < 128 && wait_operation_pending() != 0; pass++)
		wait_operation_reap(64);
}

static bool create_endpoint(resource_account_t *account, endpoint_t **out) {
	return endpoint_create(account, RESOURCE_ENDPOINT_FIXED_BYTES,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
			.queue_depth = 2,
			.maximum_inline_bytes = 8,
			.maximum_attachments = 1,
			.maximum_queued_inline_bytes = 8,
			.maximum_queued_slice_bytes = MEM_4K,
			.maximum_slice_bytes_per_message = MEM_4K,
		}, out) == 0;
}

static bool test_endpoint_reuse_and_shape(void) {
	private_test_account_t account;
	TEST_CHECK(account_init(&account, 8));
	endpoint_t *endpoint = NULL;
	TEST_CHECK(create_endpoint(&account.account, &endpoint));
	waitset_private_t *waitset = NULL;
	TEST_CHECK(waitset_private_create(&account.account, 2, &waitset) == 0);
	TEST_CHECK(waitset_private_add_endpoint(waitset, 1, endpoint,
		ENDPOINT_WAIT_SEND, &(endpoint_send_shape_t) {
			.inline_length = 1,
			.slice_bytes = MEM_4K,
		}) == -EINVAL);
	TEST_CHECK(waiter_usage(&account.account) == 0);
	TEST_CHECK(waitset_private_add_endpoint(waitset, 1, endpoint,
		ENDPOINT_WAIT_RECEIVE, NULL) == 0);
	TEST_CHECK(waiter_usage(&account.account) == 1);

	for(uint32_t iteration = 0; iteration < 2; iteration++) {
		waitset_core_wait_t *wait = NULL;
		TEST_CHECK(waitset_private_wait_begin(waitset, &wait) == 0 && wait);
		TEST_CHECK(endpoint_send(endpoint, &account.account,
			RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_message_header_t){0},
			"x", 1) == 0);
		drain_operations();
		waitset_core_record_t record;
		waitset_core_scan_t scan;
		TEST_CHECK(waitset_private_wait_scan(wait, &record, 1, &scan) == 0);
		TEST_CHECK(scan.record_count == 1 && record.registration_id == 1);
		TEST_CHECK(waitset_private_wait_end(wait, &scan) == 0);
		drain_operations();
		char payload;
		uint32_t length;
		TEST_CHECK(endpoint_receive(endpoint, &payload, 1,
			&(endpoint_message_header_t){0}, &length) == 0);
	}

	TEST_CHECK(waitset_private_remove(waitset, 1) == 0);
	TEST_CHECK(waiter_usage(&account.account) == 0);
	waitset_private_put(waitset);
	endpoint_put(endpoint);
	resource_account_release(&account.account);
	TEST_CHECK(account.releases == 1);
	return true;
}

static bool test_heterogeneous_and_owner_fallback(void) {
	private_test_account_t account;
	TEST_CHECK(account_init(&account, 8));
	endpoint_t *endpoint = NULL;
	TEST_CHECK(create_endpoint(&account.account, &endpoint));
	private_test_process_t process;
	process_init(&process, true);
	waitset_private_t *waitset = NULL;
	TEST_CHECK(waitset_private_create(&account.account, 2, &waitset) == 0);
	TEST_CHECK(waitset_private_add_endpoint(waitset, 10, endpoint,
		ENDPOINT_WAIT_RECEIVE, NULL) == 0);
	TEST_CHECK(waitset_private_add_process(waitset, 20, &process.process) == 0);

	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_private_wait_begin(waitset, &wait) == 0);
	drain_operations();
	waitset_core_record_t record;
	waitset_core_scan_t scan;
	TEST_CHECK(waitset_private_wait_scan(wait, &record, 1, &scan) == 0);
	TEST_CHECK(scan.record_count == 1 && record.registration_id == 20);
	TEST_CHECK(waitset_private_wait_end(wait, &scan) == 0);
	drain_operations();

	process_state_store(&process.process, PROCESS_ACTIVE);
	TEST_CHECK(waitset_private_wait_begin(waitset, &wait) == 0);
	wait_operation_t *operation = waitset_core_wait_operation(wait);
	TEST_CHECK(wait_operation_complete(operation, WAIT_RESULT_THREAD_DEATH, 0));
	drain_operations();
	waitset_private_put(waitset);
	wait_operation_put(operation);
	drain_operations();
	TEST_CHECK(wait_operation_pending() == 0);
	TEST_CHECK(waiter_usage(&account.account) == 0);
	endpoint_put(endpoint);
	kobject_put(&process.process.object);
	resource_account_release(&account.account);
	TEST_CHECK(process.releases == 1 && account.releases == 1);
	return true;
}

static bool test_allocation_and_quota_rollback(void) {
	private_test_account_t account;
	TEST_CHECK(account_init(&account, 1));
	endpoint_t *endpoint = NULL;
	TEST_CHECK(create_endpoint(&account.account, &endpoint));
	waitset_private_t *waitset = NULL;
	TEST_CHECK(waitset_private_create(&account.account, 1, &waitset) == 0);
	fail_after = allocations;
	TEST_CHECK(waitset_private_add_endpoint(waitset, 1, endpoint,
		ENDPOINT_WAIT_RECEIVE, NULL) == -ENOMEM);
	fail_after = SIZE_MAX;
	TEST_CHECK(waiter_usage(&account.account) == 0);
	TEST_CHECK(waitset_private_add_endpoint(waitset, 1, endpoint,
		ENDPOINT_WAIT_RECEIVE, NULL) == 0);
	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_private_wait_begin(waitset, &wait) == -EDQUOT
		&& wait == NULL);
	TEST_CHECK(waiter_usage(&account.account) == 1);
	TEST_CHECK(waitset_private_remove(waitset, 1) == 0);
	waitset_private_put(waitset);
	endpoint_put(endpoint);
	resource_account_release(&account.account);
	TEST_CHECK(account.releases == 1);
	return true;
}

static bool test_authority_revoke(void) {
	private_test_account_t account;
	TEST_CHECK(account_init(&account, 8));
	endpoint_t *endpoint = NULL;
	TEST_CHECK(create_endpoint(&account.account, &endpoint));
	capability_table_t table;
	capability_table_init(&table, 4);
	cap_handle_t endpoint_handle = CAP_HANDLE_INVALID;
	TEST_CHECK(capability_install(&table, endpoint_kobject(endpoint),
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | CAP_RIGHT_REVOKE
			| CAP_RIGHT_CLOSE,
		CAP_ENTRY_REVOCABLE, &endpoint_handle) == 0);
	capability_authority_ref_t authority = {0};
	TEST_CHECK(capability_authority_ref_acquire(&table, endpoint_handle,
		&authority) == 0);
	waitset_private_t *waitset = NULL;
	TEST_CHECK(waitset_private_create(&account.account, 1, &waitset) == 0);
	TEST_CHECK(waitset_private_add_endpoint_authorized(waitset, 1, endpoint,
		ENDPOINT_WAIT_RECEIVE, NULL, &table, endpoint_handle, &authority) == 0);
	capability_authority_ref_release(&authority);
	waitset_core_wait_t *wait = NULL;
	TEST_CHECK(waitset_private_wait_begin(waitset, &wait) == 0);
	TEST_CHECK(capability_revoke(&table, endpoint_handle) == 0);
	drain_operations();
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(waitset_core_wait_operation(wait), &detail)
		== WAIT_RESULT_REVOKED && detail == -EKEYREVOKED);
	waitset_core_scan_t scan;
	TEST_CHECK(waitset_private_wait_scan(wait, NULL, 0, &scan) == 0);
	TEST_CHECK(waitset_private_wait_end(wait, NULL) == 0);
	drain_operations();
	TEST_CHECK(waitset_private_wait_begin(waitset, &wait) == 0);
	TEST_CHECK(wait_operation_result(waitset_core_wait_operation(wait), &detail)
		== WAIT_RESULT_REVOKED && detail == -EKEYREVOKED);
	drain_operations();
	TEST_CHECK(waitset_private_wait_scan(wait, NULL, 0, &scan) == 0);
	TEST_CHECK(waitset_private_wait_end(wait, NULL) == 0);
	drain_operations();
	TEST_CHECK(waitset_private_remove(waitset, 1) == 0);
	waitset_private_put(waitset);
	capability_table_destroy(&table);
	endpoint_put(endpoint);
	resource_account_release(&account.account);
	TEST_CHECK(account.releases == 1);
	return true;
}

bool waitset_private_test(void) {
	allocations = 0;
	frees = 0;
	fail_after = SIZE_MAX;
	endpoint_set_test_backend(&(endpoint_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
		.lock = test_lock,
		.unlock = test_unlock,
	});
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
	});
	waitset_private_set_test_backend(&(waitset_private_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
	});
	capability_set_test_backend(&(capability_test_backend_t) {
		.allocate = capability_host_allocate,
		.free = capability_host_free,
		.lock = capability_host_lock,
		.unlock = capability_host_unlock,
	});
	process_waiter_set_test_backend(&(process_waiter_test_backend_t) {
		.lock = test_lock,
		.unlock = test_unlock,
	});
	TEST_CHECK(test_endpoint_reuse_and_shape());
	TEST_CHECK(test_heterogeneous_and_owner_fallback());
	TEST_CHECK(test_allocation_and_quota_rollback());
	TEST_CHECK(test_authority_revoke());
	drain_operations();
	TEST_CHECK(wait_operation_pending() == 0 && allocations == frees);
	waitset_private_set_test_backend(NULL);
	process_waiter_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	wait_operation_set_test_backend(NULL);
	endpoint_set_test_backend(NULL);
	return true;
}
