#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#include <kernel/endpoint.h>
#include <kernel/process.h>
#include <mm/memory_slice.h>

#include "test.h"

enum {
	TEST_FIXED = 0,
	TEST_QUEUED = 1,
	TEST_ACCOUNT_CATEGORIES = 2,
};

typedef struct test_account {
	resource_account_t account;
	size_t *release_count;
} test_account_t;

static size_t endpoint_allocations;
static size_t endpoint_frees;
static size_t allocation_fail_after = SIZE_MAX;
static pthread_mutex_t endpoint_test_lock = PTHREAD_MUTEX_INITIALIZER;

extern void *capability_host_allocate(size_t size);
extern void capability_host_free(void *allocation);
extern void capability_host_lock(void);
extern void capability_host_unlock(void);

void *endpoint_host_allocate(size_t size) {
	if(endpoint_allocations >= allocation_fail_after) return NULL;
	void *allocation = malloc(size);
	if(allocation) endpoint_allocations++;
	return allocation;
}

void endpoint_host_free(void *allocation) {
	if(!allocation) return;
	endpoint_frees++;
	free(allocation);
}

void endpoint_host_lock(void) {
	if(pthread_mutex_lock(&endpoint_test_lock) != 0) abort();
}

void endpoint_host_unlock(void) {
	if(pthread_mutex_unlock(&endpoint_test_lock) != 0) abort();
}

static void test_account_release(resource_account_t *base) {
	test_account_t *account = container_of(base, test_account_t, account);
	(*account->release_count)++;
}

static bool account_init(test_account_t *account, size_t *release_count,
		uint64_t fixed_quota, uint64_t queued_quota) {
	uint64_t quotas[TEST_ACCOUNT_CATEGORIES] = {
		[TEST_FIXED] = fixed_quota,
		[TEST_QUEUED] = queued_quota,
	};
	memset(account, 0, sizeof(*account));
	account->release_count = release_count;
	return resource_account_init(&account->account, quotas,
		TEST_ACCOUNT_CATEGORIES, test_account_release) == 0;
}

static bool account_init_child(test_account_t *account, size_t *release_count,
		resource_account_t *parent, uint64_t fixed_quota,
		uint64_t queued_quota) {
	uint64_t quotas[TEST_ACCOUNT_CATEGORIES] = {
		[TEST_FIXED] = fixed_quota,
		[TEST_QUEUED] = queued_quota,
	};
	memset(account, 0, sizeof(*account));
	account->release_count = release_count;
	return resource_account_init_child(&account->account, parent, quotas,
		TEST_ACCOUNT_CATEGORIES, test_account_release) == 0;
}

static bool process_account_init(test_account_t *account,
		size_t *release_count, uint64_t waiter_quota, uint64_t deadline_quota) {
	uint64_t quotas[PROCESS_RESOURCE_CATEGORY_COUNT] = {
		[PROCESS_RESOURCE_ENDPOINT_FIXED] = UINT64_MAX,
		[PROCESS_RESOURCE_QUEUED_MESSAGE] = UINT64_MAX,
		[PROCESS_RESOURCE_WAITER] = waiter_quota,
		[PROCESS_RESOURCE_DEADLINE] = deadline_quota,
		[PROCESS_RESOURCE_FUTEX_REGISTRATION] = UINT64_MAX,
	};
	memset(account, 0, sizeof(*account));
	account->release_count = release_count;
	return resource_account_init(&account->account, quotas,
		PROCESS_RESOURCE_CATEGORY_COUNT, test_account_release) == 0;
}

static uint64_t account_usage(resource_account_t *account, size_t category) {
	uint64_t usage = UINT64_MAX;
	if(resource_account_read(account, category, &usage, NULL) != 0) abort();
	return usage;
}

typedef struct endpoint_test_slice {
	memory_slice_t slice;
	size_t releases;
} endpoint_test_slice_t;

static void endpoint_test_slice_release(kobject_t *base) {
	endpoint_test_slice_t *slice = container_of(base, endpoint_test_slice_t,
		slice.object);
	slice->releases++;
}

static void endpoint_test_slice_init(endpoint_test_slice_t *slice,
		size_t length) {
	memset(slice, 0, sizeof(*slice));
	kobject_init(&slice->slice.object, KOBJECT_TYPE_MEMORY_SLICE,
		endpoint_test_slice_release);
	slice->slice.length = length;
}

static int endpoint_test_slice_lookup(capability_table_t *table,
		cap_handle_t handle) {
	kobject_t *object = NULL;
	int ret = capability_lookup(table, handle, KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, &object);
	if(ret == 0) kobject_put(object);
	return ret;
}

static capability_batch_item_t endpoint_test_attachment(cap_handle_t source,
		capability_batch_mode_t mode) {
	return (capability_batch_item_t) {
		.source = source,
		.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE,
		.flags = 0,
		.mode = mode,
	};
}

typedef struct endpoint_wait_record {
	uint32_t wakes;
	wait_result_t result;
} endpoint_wait_record_t;

static void endpoint_wait_record_wake(void *context, wait_result_t result) {
	endpoint_wait_record_t *record = context;
	record->wakes++;
	record->result = result;
}

static bool endpoint_waiter_test(void) {
	size_t releases = 0;
	test_account_t account;
	TEST_CHECK(account_init(&account, &releases, UINT64_MAX, UINT64_MAX));
	endpoint_t *endpoint = NULL;
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 1,
		.maximum_queued_inline_bytes = 1,
	};
	TEST_CHECK(endpoint_create(&account.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);
	endpoint_waiter_t receive_waiter;
	endpoint_wait_record_t receive_record = {0};
	endpoint_waiter_init(&receive_waiter);
	TEST_CHECK(endpoint_waiter_attach(endpoint, &receive_waiter,
		ENDPOINT_WAIT_RECEIVE, 0, 0, endpoint_wait_record_wake,
		&receive_record) == 0);
	endpoint_inspect_t inspect;
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0
		&& inspect.receive_waiter_count == 1);
	endpoint_message_header_t header = {0};
	TEST_CHECK(endpoint_send(endpoint, &account.account, TEST_QUEUED,
		&header, "x", 1) == 0);
	TEST_CHECK(receive_record.wakes == 1
		&& receive_record.result == WAIT_RESULT_CONDITION);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0
		&& inspect.receive_waiter_count == 0);

	endpoint_waiter_t send_waiter;
	endpoint_wait_record_t send_record = {0};
	endpoint_waiter_init(&send_waiter);
	TEST_CHECK(endpoint_waiter_attach(endpoint, &send_waiter,
		ENDPOINT_WAIT_SEND, 1, 0, endpoint_wait_record_wake,
		&send_record) == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0
		&& inspect.send_waiter_count == 1);
	char payload;
	uint32_t length;
	TEST_CHECK(endpoint_receive(endpoint, &payload, 1, &header, &length) == 0);
	TEST_CHECK(send_record.wakes == 1
		&& send_record.result == WAIT_RESULT_CONDITION);

	endpoint_waiter_t close_waiter;
	endpoint_wait_record_t close_record = {0};
	endpoint_waiter_init(&close_waiter);
	TEST_CHECK(endpoint_waiter_attach(endpoint, &close_waiter,
		ENDPOINT_WAIT_RECEIVE, 0, 0, endpoint_wait_record_wake,
		&close_record) == 0);
	TEST_CHECK(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_SEND) == 0);
	TEST_CHECK(close_record.wakes == 1
		&& close_record.result == WAIT_RESULT_CLOSED);
	endpoint_waiter_detach(&receive_waiter);
	endpoint_waiter_detach(&send_waiter);
	endpoint_waiter_detach(&close_waiter);
	endpoint_put(endpoint);
	resource_account_release(&account.account);
	TEST_CHECK(releases == 1);
	return true;
}

static bool endpoint_wait_accounting_test(void) {
	size_t releases = 0;
	test_account_t account;
	TEST_CHECK(process_account_init(&account, &releases, 2, 1));
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 1,
		.maximum_queued_inline_bytes = 1,
	};
	endpoint_t *endpoints[3] = {0};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(endpoints); i++)
		TEST_CHECK(endpoint_create(&account.account,
			PROCESS_RESOURCE_ENDPOINT_FIXED,
			PROCESS_RESOURCE_QUEUED_MESSAGE, &limits, &endpoints[i]) == 0);

	endpoint_test_accounted_wait_t waits[3];
	endpoint_wait_record_t records[3] = {0};
	TEST_CHECK(endpoint_test_accounted_wait_attach(endpoints[0], &waits[0],
		&account.account, false, ENDPOINT_WAIT_RECEIVE,
		endpoint_wait_record_wake, &records[0]) == 0);
	TEST_CHECK(endpoint_test_accounted_wait_attach(endpoints[1], &waits[1],
		&account.account, true, ENDPOINT_WAIT_RECEIVE,
		endpoint_wait_record_wake, &records[1]) == 0);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_WAITER) == 2);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_DEADLINE) == 1);

	TEST_CHECK(endpoint_test_accounted_wait_attach(endpoints[2], &waits[2],
		&account.account, false, ENDPOINT_WAIT_RECEIVE,
		endpoint_wait_record_wake, &records[2]) == -EDQUOT);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_WAITER) == 2);
	TEST_CHECK(endpoint_test_accounted_wait_attach(endpoints[2], &waits[2],
		&account.account, true, ENDPOINT_WAIT_RECEIVE,
		endpoint_wait_record_wake, &records[2]) == -EDQUOT);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_WAITER) == 2);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_DEADLINE) == 1);

	endpoint_test_accounted_wait_cleanup(&waits[0]);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_WAITER) == 1);
	TEST_CHECK(endpoint_test_accounted_wait_attach(endpoints[2], &waits[2],
		&account.account, true, ENDPOINT_WAIT_RECEIVE,
		endpoint_wait_record_wake, &records[2]) == -EDQUOT);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_WAITER) == 1);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_DEADLINE) == 1);

	endpoint_message_header_t header = {0};
	TEST_CHECK(endpoint_send(endpoints[0], &account.account,
		PROCESS_RESOURCE_QUEUED_MESSAGE, &header, "x", 1) == 0);
	TEST_CHECK(endpoint_test_accounted_wait_attach(endpoints[0], &waits[0],
		&account.account, false, ENDPOINT_WAIT_RECEIVE,
		endpoint_wait_record_wake, &records[0]) == 1);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_WAITER) == 1);

	TEST_CHECK(endpoint_shutdown(endpoints[1], ENDPOINT_SHUTDOWN_RECEIVE) == 0);
	TEST_CHECK(records[1].wakes == 1
		&& records[1].result == WAIT_RESULT_CLOSED);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_WAITER) == 1);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_DEADLINE) == 1);
	endpoint_test_accounted_wait_cleanup(&waits[1]);
	endpoint_test_accounted_wait_cleanup(&waits[1]);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_WAITER) == 0);
	TEST_CHECK(account_usage(&account.account, PROCESS_RESOURCE_DEADLINE) == 0);

	for(size_t i = 0; i < TEST_ARRAY_SIZE(endpoints); i++)
		endpoint_put(endpoints[i]);
	resource_account_release(&account.account);
	TEST_CHECK(releases == 1);
	return true;
}

static bool endpoint_fifo_and_limits_test(void) {
	size_t owner_releases = 0;
	size_t sender_releases = 0;
	test_account_t owner;
	test_account_t sender;
	TEST_CHECK(account_init(&owner, &owner_releases, UINT64_MAX, UINT64_MAX));
	TEST_CHECK(account_init(&sender, &sender_releases, UINT64_MAX, UINT64_MAX));
	endpoint_limits_t limits = {
		.queue_depth = 2,
		.maximum_inline_bytes = 4,
		.maximum_queued_inline_bytes = 5,
	};
	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(&owner.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);
	TEST_CHECK(endpoint_kobject(endpoint)->type == KOBJECT_TYPE_ENDPOINT);
	TEST_CHECK(account_usage(&owner.account, TEST_FIXED) != 0);

	endpoint_message_header_t first = {
		.transaction_tag = 1, .user_cookie = 11, .opcode = 101,
	};
	endpoint_message_header_t second = {
		.transaction_tag = 2, .user_cookie = 22, .opcode = 202,
	};
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &first,
		"abcde", 5) == -EMSGSIZE);
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &first,
		"abcd", 4) == 0);
	uint64_t owner_queued = account_usage(&owner.account, TEST_QUEUED);
	uint64_t sender_queued = account_usage(&sender.account, TEST_QUEUED);
	TEST_CHECK(owner_queued != 0 && owner_queued == sender_queued);
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &second,
		"xy", 2) == -EAGAIN);
	TEST_CHECK(account_usage(&owner.account, TEST_QUEUED) == owner_queued);
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &second,
		"z", 1) == 0);
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &second,
		NULL, 0) == -EAGAIN);

	endpoint_message_header_t received = {0};
	uint32_t received_length = 0;
	char payload[8] = {0};
	TEST_CHECK(endpoint_receive(endpoint, payload, 3, &received,
		&received_length) == -EMSGSIZE);
	TEST_CHECK(received_length == 4);
	TEST_CHECK(endpoint_receive(endpoint, payload, sizeof(payload), &received,
		&received_length) == 0);
	TEST_CHECK(received.transaction_tag == 1 && received.opcode == 101);
	TEST_CHECK(received_length == 4 && memcmp(payload, "abcd", 4) == 0);
	TEST_CHECK(endpoint_receive(endpoint, payload, sizeof(payload), &received,
		&received_length) == 0);
	TEST_CHECK(received.transaction_tag == 2 && received.opcode == 202);
	TEST_CHECK(received_length == 1 && payload[0] == 'z');
	TEST_CHECK(endpoint_receive(endpoint, payload, sizeof(payload), &received,
		&received_length) == -EAGAIN);
	TEST_CHECK(account_usage(&owner.account, TEST_QUEUED) == 0);
	TEST_CHECK(account_usage(&sender.account, TEST_QUEUED) == 0);

	TEST_CHECK(endpoint_try_get(endpoint));
	endpoint_put(endpoint);
	TEST_CHECK(endpoint_inspect(endpoint, &(endpoint_inspect_t){0}) == 0);
	endpoint_put(endpoint);
	TEST_CHECK(account_usage(&owner.account, TEST_FIXED) == 0);
	resource_account_release(&owner.account);
	resource_account_release(&sender.account);
	TEST_CHECK(owner_releases == 1 && sender_releases == 1);
	return true;
}

static bool endpoint_shutdown_and_inspect_test(void) {
	size_t owner_releases = 0;
	size_t sender_releases = 0;
	test_account_t owner;
	test_account_t sender;
	TEST_CHECK(account_init(&owner, &owner_releases, UINT64_MAX, UINT64_MAX));
	TEST_CHECK(account_init(&sender, &sender_releases, UINT64_MAX, UINT64_MAX));
	endpoint_limits_t limits = {
		.queue_depth = 3,
		.maximum_inline_bytes = 8,
		.maximum_queued_inline_bytes = 16,
	};
	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(&owner.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);
	endpoint_inspect_t inspect;
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.lifecycle == ENDPOINT_LIFECYCLE_LIVE);
	TEST_CHECK(inspect.state_flags == 0 && inspect.state_sequence == 1);
	TEST_CHECK(inspect.queue_depth == 3 && inspect.queued_slice_bytes == 0);
	TEST_CHECK(inspect.send_waiter_count == 0
		&& inspect.receive_waiter_count == 0);

	endpoint_message_header_t header = {.opcode = 7};
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &header,
		"one", 3) == 0);
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &header,
		"two", 3) == 0);
	TEST_CHECK(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_SEND) == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.lifecycle == ENDPOINT_LIFECYCLE_LIVE);
	TEST_CHECK(inspect.state_flags == (ENDPOINT_STATE_SEND_CLOSED
		| ENDPOINT_STATE_DRAIN_PENDING));
	TEST_CHECK(inspect.queue_count == 2 && inspect.queued_inline_bytes == 6);
	uint64_t sequence = inspect.state_sequence;
	TEST_CHECK(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_SEND) == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.state_sequence == sequence);
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &header,
		NULL, 0) == -EPIPE);

	char payload[8];
	uint32_t length;
	TEST_CHECK(endpoint_receive(endpoint, payload, sizeof(payload), &header,
		&length) == 0);
	TEST_CHECK(endpoint_receive(endpoint, payload, sizeof(payload), &header,
		&length) == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.state_flags == ENDPOINT_STATE_SEND_CLOSED);
	TEST_CHECK(endpoint_receive(endpoint, payload, sizeof(payload), &header,
		&length) == -EPIPE);

	endpoint_put(endpoint);
	resource_account_release(&owner.account);
	resource_account_release(&sender.account);
	TEST_CHECK(owner_releases == 1 && sender_releases == 1);

	owner_releases = 0;
	sender_releases = 0;
	TEST_CHECK(account_init(&owner, &owner_releases, UINT64_MAX, UINT64_MAX));
	TEST_CHECK(account_init(&sender, &sender_releases, UINT64_MAX, UINT64_MAX));
	TEST_CHECK(endpoint_create(&owner.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &header,
		"discard", 7) == 0);
	TEST_CHECK(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_RECEIVE) == 0);
	TEST_CHECK(account_usage(&owner.account, TEST_QUEUED) == 0);
	TEST_CHECK(account_usage(&sender.account, TEST_QUEUED) == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.lifecycle == ENDPOINT_LIFECYCLE_DEAD);
	TEST_CHECK(inspect.state_flags == (ENDPOINT_STATE_SEND_CLOSED
		| ENDPOINT_STATE_RECEIVE_CLOSED
		| ENDPOINT_STATE_DISCARD_COMPLETED));
	endpoint_put(endpoint);
	resource_account_release(&owner.account);
	resource_account_release(&sender.account);
	TEST_CHECK(owner_releases == 1 && sender_releases == 1);

	owner_releases = 0;
	sender_releases = 0;
	TEST_CHECK(account_init(&owner, &owner_releases, UINT64_MAX, UINT64_MAX));
	TEST_CHECK(account_init(&sender, &sender_releases, UINT64_MAX, UINT64_MAX));
	TEST_CHECK(endpoint_create(&owner.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);
	TEST_CHECK(endpoint_send(endpoint, &sender.account, TEST_QUEUED, &header,
		"discard", 7) == 0);
	TEST_CHECK(endpoint_owner_dead(endpoint) == 0);
	TEST_CHECK(account_usage(&owner.account, TEST_QUEUED) == 0);
	TEST_CHECK(account_usage(&sender.account, TEST_QUEUED) == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.lifecycle == ENDPOINT_LIFECYCLE_DEAD);
	TEST_CHECK(inspect.state_flags == (ENDPOINT_STATE_SEND_CLOSED
		| ENDPOINT_STATE_RECEIVE_CLOSED
		| ENDPOINT_STATE_DISCARD_COMPLETED
		| ENDPOINT_STATE_OWNER_DEATH_TRIGGERED));
	TEST_CHECK(inspect.queue_count == 0 && inspect.queued_inline_bytes == 0);
	sequence = inspect.state_sequence;
	TEST_CHECK(endpoint_owner_dead(endpoint) == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.state_sequence == sequence);
	TEST_CHECK(endpoint_receive(endpoint, payload, sizeof(payload), &header,
		&length) == -EPIPE);
	endpoint_put(endpoint);
	resource_account_release(&owner.account);
	resource_account_release(&sender.account);
	TEST_CHECK(owner_releases == 1 && sender_releases == 1);
	return true;
}

static bool endpoint_accounting_and_lifecycle_test(void) {
	size_t releases = 0;
	test_account_t account;
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 1,
		.maximum_queued_inline_bytes = 1,
	};
	endpoint_t *endpoint = NULL;
	TEST_CHECK(account_init(&account, &releases, 1, UINT64_MAX));
	TEST_CHECK(endpoint_create(&account.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == -EDQUOT);
	TEST_CHECK(account_usage(&account.account, TEST_FIXED) == 0);
	resource_account_release(&account.account);
	TEST_CHECK(releases == 1);

	releases = 0;
	TEST_CHECK(account_init(&account, &releases, UINT64_MAX, 1));
	TEST_CHECK(endpoint_create(&account.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);
	endpoint_message_header_t header = {0};
	TEST_CHECK(endpoint_send(endpoint, &account.account, TEST_QUEUED, &header,
		NULL, 0) == -EDQUOT);
	TEST_CHECK(account_usage(&account.account, TEST_QUEUED) == 0);
	TEST_CHECK(endpoint_try_get(endpoint));
	endpoint_put(endpoint);
	endpoint_put(endpoint);
	TEST_CHECK(account_usage(&account.account, TEST_FIXED) == 0);
	TEST_CHECK(releases == 0);
	resource_account_release(&account.account);
	TEST_CHECK(releases == 1);

	releases = 0;
	TEST_CHECK(account_init(&account, &releases, UINT64_MAX, UINT64_MAX));
	allocation_fail_after = endpoint_allocations + 1;
	TEST_CHECK(endpoint_create(&account.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == -ENOMEM);
	allocation_fail_after = SIZE_MAX;
	TEST_CHECK(account_usage(&account.account, TEST_FIXED) == 0);
	resource_account_release(&account.account);
	TEST_CHECK(releases == 1);
	return true;
}

static bool endpoint_attachment_transaction_test(void) {
	size_t owner_releases = 0;
	size_t sender_releases = 0;
	test_account_t owner;
	test_account_t sender;
	TEST_CHECK(account_init(&owner, &owner_releases, UINT64_MAX, UINT64_MAX));
	TEST_CHECK(account_init(&sender, &sender_releases, UINT64_MAX, UINT64_MAX));
	endpoint_limits_t limits = {
		.queue_depth = 2,
		.maximum_inline_bytes = 8,
		.maximum_attachments = 2,
		.maximum_queued_inline_bytes = 16,
		.maximum_queued_slice_bytes = 3 * MEM_4K,
		.maximum_slice_bytes_per_message = 3 * MEM_4K,
	};
	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(&owner.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);

	const uint64_t source_rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE
		| CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE;
	const uint32_t source_flags = CAP_ENTRY_TRANSFERABLE
		| CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE;
	capability_table_t source;
	capability_table_init(&source, 8);
	endpoint_test_slice_t copy_slice;
	endpoint_test_slice_t move_slice;
	endpoint_test_slice_init(&copy_slice, MEM_4K);
	endpoint_test_slice_init(&move_slice, 2 * MEM_4K);
	cap_handle_t copy_handle;
	cap_handle_t move_handle;
	TEST_CHECK(capability_install(&source, &copy_slice.slice.object,
		source_rights, source_flags, &copy_handle) == 0);
	TEST_CHECK(capability_install(&source, &move_slice.slice.object,
		source_rights, source_flags, &move_handle) == 0);

	capability_batch_item_t items[] = {
		endpoint_test_attachment(copy_handle, CAP_BATCH_COPY),
		endpoint_test_attachment(move_handle, CAP_BATCH_MOVE),
	};
	capability_batch_transaction_t send;
	TEST_CHECK(capability_batch_prepare(&source, items, 2, &send) == 0);
	endpoint_message_header_t header = {
		.transaction_tag = 41,
		.user_cookie = 42,
		.opcode = 43,
	};
	TEST_CHECK(endpoint_send_prepared(endpoint, &sender.account, TEST_QUEUED,
		&header, "data", 4, &send) == 0);
	TEST_CHECK(send.state == CAP_BATCH_TRANSACTION_CLOSED);
	TEST_CHECK(endpoint_test_slice_lookup(&source, copy_handle) == 0);
	TEST_CHECK(endpoint_test_slice_lookup(&source, move_handle) != 0);
	endpoint_inspect_t inspect;
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.queue_count == 1 && inspect.queued_inline_bytes == 4);
	TEST_CHECK(inspect.queued_slice_bytes == 3 * MEM_4K);

	cap_handle_t extra_handle;
	TEST_CHECK(capability_duplicate(&source, copy_handle, source_rights,
		source_flags, &extra_handle) == 0);
	capability_batch_item_t extra = endpoint_test_attachment(extra_handle,
		CAP_BATCH_COPY);
	capability_batch_transaction_t capacity_send;
	TEST_CHECK(capability_batch_prepare(&source, &extra, 1,
		&capacity_send) == 0);
	TEST_CHECK(endpoint_send_prepared(endpoint, &sender.account, TEST_QUEUED,
		&header, NULL, 0, &capacity_send) == -EAGAIN);
	TEST_CHECK(capacity_send.state == CAP_BATCH_TRANSACTION_PREPARED);
	TEST_CHECK(endpoint_test_slice_lookup(&source, extra_handle) == 0);
	capability_batch_abort(&capacity_send);

	endpoint_test_slice_t oversized_slice;
	endpoint_test_slice_init(&oversized_slice, 4 * MEM_4K);
	cap_handle_t oversized_handle;
	TEST_CHECK(capability_install(&source, &oversized_slice.slice.object,
		source_rights, source_flags, &oversized_handle) == 0);
	capability_batch_item_t oversized = endpoint_test_attachment(
		oversized_handle, CAP_BATCH_COPY);
	capability_batch_transaction_t oversized_send;
	TEST_CHECK(capability_batch_prepare(&source, &oversized, 1,
		&oversized_send) == 0);
	TEST_CHECK(endpoint_send_prepared(endpoint, &sender.account, TEST_QUEUED,
		&header, NULL, 0, &oversized_send) == -EMSGSIZE);
	TEST_CHECK(oversized_send.state == CAP_BATCH_TRANSACTION_PREPARED);
	capability_batch_abort(&oversized_send);

	capability_table_t tiny_target;
	capability_table_init(&tiny_target, 1);
	endpoint_receive_transaction_t receive;
	endpoint_receive_result_t result;
	TEST_CHECK(endpoint_receive_prepare(endpoint, &tiny_target, 4, 2,
		&receive, &result) == -EDQUOT);
	TEST_CHECK(tiny_target.occupied == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0
		&& inspect.queue_count == 1);
	capability_table_destroy(&tiny_target);

	capability_table_t target;
	capability_table_init(&target, 8);
	TEST_CHECK(endpoint_receive_prepare(endpoint, &target, 4, 2,
		&receive, &result) == 0);
	TEST_CHECK(result.header.transaction_tag == 41
		&& result.attachment_count == 2 && result.payload_length == 4);
	TEST_CHECK(memcmp(result.payload, "data", 4) == 0);
	cap_handle_t aborted_future = result.attachments[0].handle;
	TEST_CHECK(endpoint_test_slice_lookup(&target,
		result.attachments[0].handle) == -EAGAIN);
	TEST_CHECK(endpoint_test_slice_lookup(&target,
		result.attachments[1].handle) == -EAGAIN);
	endpoint_receive_abort(&receive);
	TEST_CHECK(endpoint_test_slice_lookup(&target, aborted_future) != 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0
		&& inspect.queue_count == 1);

	TEST_CHECK(endpoint_receive_prepare(endpoint, &target, 4, 2,
		&receive, &result) == 0);
	cap_handle_t received_copy = result.attachments[0].handle;
	cap_handle_t received_move = result.attachments[1].handle;
	TEST_CHECK(endpoint_test_slice_lookup(&target, received_copy) == -EAGAIN);
	TEST_CHECK(endpoint_receive_commit(&receive) == 0);
	TEST_CHECK(endpoint_test_slice_lookup(&target, received_copy) == 0);
	TEST_CHECK(endpoint_test_slice_lookup(&target, received_move) == 0);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0);
	TEST_CHECK(inspect.queue_count == 0 && inspect.queued_inline_bytes == 0
		&& inspect.queued_slice_bytes == 0);

	capability_table_destroy(&source);
	capability_table_destroy(&target);
	endpoint_put(endpoint);
	resource_account_release(&owner.account);
	resource_account_release(&sender.account);
	kobject_put(&copy_slice.slice.object);
	kobject_put(&move_slice.slice.object);
	kobject_put(&oversized_slice.slice.object);
	TEST_CHECK(copy_slice.releases == 1 && move_slice.releases == 1);
	TEST_CHECK(oversized_slice.releases == 1);
	TEST_CHECK(owner_releases == 1 && sender_releases == 1);
	return true;
}

static bool endpoint_discard_move_test(void) {
	size_t releases = 0;
	test_account_t account;
	TEST_CHECK(account_init(&account, &releases, UINT64_MAX, UINT64_MAX));
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 0,
		.maximum_attachments = 1,
		.maximum_queued_inline_bytes = 0,
		.maximum_queued_slice_bytes = MEM_4K,
		.maximum_slice_bytes_per_message = MEM_4K,
	};
	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(&account.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);
	capability_table_t source;
	capability_table_init(&source, 4);
	endpoint_test_slice_t slice;
	endpoint_test_slice_init(&slice, MEM_4K);
	cap_handle_t handle;
	const uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_TRANSFER
		| CAP_RIGHT_CLOSE;
	TEST_CHECK(capability_install(&source, &slice.slice.object, rights,
		CAP_ENTRY_TRANSFERABLE, &handle) == 0);
	capability_batch_item_t item = endpoint_test_attachment(handle,
		CAP_BATCH_MOVE);
	capability_batch_transaction_t send;
	TEST_CHECK(capability_batch_prepare(&source, &item, 1, &send) == 0);
	TEST_CHECK(endpoint_send_prepared(endpoint, &account.account, TEST_QUEUED,
		&(endpoint_message_header_t){0}, NULL, 0, &send) == 0);
	TEST_CHECK(endpoint_test_slice_lookup(&source, handle) != 0);
	capability_table_t target;
	capability_table_init(&target, 2);
	endpoint_receive_transaction_t receive;
	endpoint_receive_result_t result;
	TEST_CHECK(endpoint_receive_prepare(endpoint, &target, 0, 1, &receive,
		&result) == 0);
	TEST_CHECK(endpoint_test_slice_lookup(&target,
		result.attachments[0].handle) == -EAGAIN);
	TEST_CHECK(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_RECEIVE) == 0);
	TEST_CHECK(endpoint_test_slice_lookup(&source, handle) != 0);
	TEST_CHECK(endpoint_test_slice_lookup(&target,
		result.attachments[0].handle) != 0);
	endpoint_receive_abort(&receive);
	TEST_CHECK(account_usage(&account.account, TEST_QUEUED) == 0);
	capability_table_destroy(&source);
	capability_table_destroy(&target);
	endpoint_put(endpoint);
	resource_account_release(&account.account);
	kobject_put(&slice.slice.object);
	TEST_CHECK(slice.releases == 1 && releases == 1);
	return true;
}

static bool endpoint_move_accounting_test(void) {
	size_t endpoint_releases = 0;
	test_account_t endpoint_account;
	TEST_CHECK(account_init(&endpoint_account, &endpoint_releases, UINT64_MAX,
		UINT64_MAX));
	endpoint_limits_t limits = {
		.queue_depth = 1,
		.maximum_inline_bytes = 0,
		.maximum_attachments = 1,
		.maximum_queued_inline_bytes = 0,
		.maximum_queued_slice_bytes = MEM_4K,
		.maximum_slice_bytes_per_message = MEM_4K,
	};
	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(&endpoint_account.account, TEST_FIXED, TEST_QUEUED,
		&limits, &endpoint) == 0);

	size_t root_releases = 0;
	size_t source_releases = 0;
	size_t target_releases = 0;
	test_account_t root;
	test_account_t source_account;
	test_account_t target_account;
	TEST_CHECK(account_init(&root, &root_releases, 1, UINT64_MAX));
	TEST_CHECK(account_init_child(&source_account, &source_releases,
		&root.account, 1, UINT64_MAX));
	TEST_CHECK(account_init_child(&target_account, &target_releases,
		&root.account, 1, UINT64_MAX));
	capability_table_t source;
	capability_table_t target;
	capability_table_init(&source, 2);
	capability_table_init(&target, 2);
	capability_table_bind_resource_account(&source, &source_account.account,
		TEST_FIXED);
	capability_table_bind_resource_account(&target, &target_account.account,
		TEST_FIXED);
	endpoint_test_slice_t slice;
	endpoint_test_slice_init(&slice, MEM_4K);
	const uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_TRANSFER
		| CAP_RIGHT_CLOSE;
	cap_handle_t handle;
	TEST_CHECK(capability_install(&source, &slice.slice.object, rights,
		CAP_ENTRY_TRANSFERABLE, &handle) == 0);
	capability_batch_item_t item = endpoint_test_attachment(handle,
		CAP_BATCH_MOVE);
	capability_batch_transaction_t send;
	TEST_CHECK(capability_batch_prepare(&source, &item, 1, &send) == 0);
	TEST_CHECK(endpoint_send_prepared(endpoint, &endpoint_account.account,
		TEST_QUEUED, &(endpoint_message_header_t){0}, NULL, 0, &send) == 0);
	TEST_CHECK(account_usage(&root.account, TEST_FIXED) == 1
		&& account_usage(&source_account.account, TEST_FIXED) == 1);
	endpoint_receive_transaction_t receive;
	endpoint_receive_result_t result;
	TEST_CHECK(endpoint_receive_prepare(endpoint, &target, 0, 1, &receive,
		&result) == 0);
	TEST_CHECK(account_usage(&target_account.account, TEST_FIXED) == 0);
	TEST_CHECK(endpoint_receive_commit(&receive) == 0);
	TEST_CHECK(account_usage(&root.account, TEST_FIXED) == 1
		&& account_usage(&source_account.account, TEST_FIXED) == 0
		&& account_usage(&target_account.account, TEST_FIXED) == 1);
	TEST_CHECK(endpoint_test_slice_lookup(&target,
		result.attachments[0].handle) == 0);

	capability_table_destroy(&source);
	capability_table_destroy(&target);
	endpoint_put(endpoint);
	resource_account_release(&source_account.account);
	resource_account_release(&target_account.account);
	resource_account_release(&root.account);
	resource_account_release(&endpoint_account.account);
	kobject_put(&slice.slice.object);
	TEST_CHECK(root_releases == 1 && source_releases == 1
		&& target_releases == 1 && endpoint_releases == 1 && slice.releases == 1);
	return true;
}

bool endpoint_test(void) {
	const endpoint_test_backend_t backend = {
		.allocate = endpoint_host_allocate,
		.free = endpoint_host_free,
		.lock = endpoint_host_lock,
		.unlock = endpoint_host_unlock,
	};
	const capability_test_backend_t capability_backend = {
		.allocate = capability_host_allocate,
		.free = capability_host_free,
		.lock = capability_host_lock,
		.unlock = capability_host_unlock,
	};
	endpoint_set_test_backend(&backend);
	capability_set_test_backend(&capability_backend);
	size_t allocation_baseline = endpoint_allocations - endpoint_frees;
	TEST_CHECK(endpoint_fifo_and_limits_test());
	TEST_CHECK(endpoint_shutdown_and_inspect_test());
	TEST_CHECK(endpoint_accounting_and_lifecycle_test());
	TEST_CHECK(endpoint_attachment_transaction_test());
	TEST_CHECK(endpoint_discard_move_test());
	TEST_CHECK(endpoint_move_accounting_test());
	TEST_CHECK(endpoint_waiter_test());
	TEST_CHECK(endpoint_wait_accounting_test());
	TEST_CHECK(endpoint_allocations - endpoint_frees == allocation_baseline);
	capability_set_test_backend(NULL);
	endpoint_set_test_backend(NULL);
	return true;
}
