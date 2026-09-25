#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <kernel/call_completion.h>
#include <kernel/call_capability.h>
#include <kernel/deadline.h>
#include <kernel/endpoint.h>
#include <kernel/process.h>
#include <kernel/resource_domain.h>
#include <kernel/user_copy.h>
#include <kernel/user_output_transaction.h>

#include "test.h"

typedef struct completion_race {
	call_completion_t *completion;
	volatile uint32_t *start;
	bool reply;
	bool won;
} completion_race_t;

static size_t allocations;
static size_t frees;
static pthread_mutex_t deadline_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t endpoint_mutex = PTHREAD_MUTEX_INITIALIZER;
static int output_prepare_error;

extern void *capability_host_allocate(size_t size);
extern void capability_host_free(void *allocation);
extern void capability_host_lock(void);
extern void capability_host_unlock(void);

static void *test_allocate(size_t size) {
	void *allocation = calloc(1, size);
	if(allocation) allocations++;
	return allocation;
}

static void test_free(void *allocation) {
	if(allocation) frees++;
	free(allocation);
}

static void account_release(resource_account_t *account) {
	(void)account;
}

static void process_release(kobject_t *object) {
	(void)object;
}

static bool account_init(resource_account_t *account) {
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = UINT64_MAX;
	return resource_account_init(account, quotas, RESOURCE_CATEGORY_COUNT,
		account_release) == 0;
}

static void drain(void) {
	for(uint32_t pass = 0; pass < 64 && wait_operation_pending(); pass++)
		wait_operation_reap(32);
}

static void deadline_lock(void) {
	(void)pthread_mutex_lock(&deadline_mutex);
}

static void deadline_unlock(void) {
	(void)pthread_mutex_unlock(&deadline_mutex);
}

static void endpoint_lock(void) {
	(void)pthread_mutex_lock(&endpoint_mutex);
}

static void endpoint_unlock(void) {
	(void)pthread_mutex_unlock(&endpoint_mutex);
}

static int user_copy_from(void *destination, const void *source, size_t size) {
	memcpy(destination, source, size);
	return 0;
}

static int user_copy_to(void *destination, const void *source, size_t size) {
	memcpy(destination, source, size);
	return 0;
}

static int publication_fault_stabilize(address_space_t *address_space,
		uintptr_t vaddr, size_t size, uint32_t access,
		address_space_user_range_reservation_t *reservation) {
	(void)access;
	*reservation = (address_space_user_range_reservation_t) {
		.address_space = address_space,
		.vaddr = vaddr,
		.size = size,
		.active = true,
	};
	return 0;
}

static void publication_fault_release(
		address_space_user_range_reservation_t *reservation) {
	reservation->active = false;
	reservation->address_space = NULL;
}

static int output_prepare(user_output_transaction_t *transaction,
		address_space_t *address_space, uintptr_t vaddr, size_t size) {
	(void)address_space;
	if(output_prepare_error) {
		int ret = output_prepare_error;
		output_prepare_error = 0;
		return ret;
	}
	transaction->page_count = 1;
	transaction->pages[0] = (user_output_transaction_page_t) {
		.kernel_address = vaddr,
		.offset = 0,
		.length = size,
	};
	return 0;
}

static void output_publish_span(user_output_transaction_t *transaction,
		size_t offset, const void *source, size_t size) {
	memcpy((void *)(transaction->pages[0].kernel_address + offset), source, size);
}

static void output_release(user_output_transaction_t *transaction) {
	(void)transaction;
}

static void publication_fault_before_commit(process_t *process) {
	capability_table_stop_accepting(&process->capabilities);
}

static uint64_t usage(resource_account_t *account, size_t category) {
	uint64_t value = UINT64_MAX;
	if(resource_account_read(account, category, &value, NULL) != 0) abort();
	return value;
}

static void *race_worker(void *opaque) {
	completion_race_t *race = opaque;
	while(!atomic_load(race->start, ATOMIC_ACQUIRE)) { }
	race->won = race->reply
		? call_completion_reply(race->completion, 71, "ok", 2)
		: call_completion_cancel(race->completion);
	return NULL;
}

static bool test_reply_and_read(resource_account_t *account) {
	call_completion_t *completion = NULL;
	TEST_CHECK(call_completion_create(account, &completion) == 0);
	TEST_CHECK(call_completion_read(completion,
		&(call_completion_record_t){0}) == -EAGAIN);
	TEST_CHECK(call_completion_reply(completion, 42, "reply", 5));
	TEST_CHECK(!call_completion_cancel(completion));
	call_completion_record_t record;
	TEST_CHECK(call_completion_read(completion, &record) == 0);
	TEST_CHECK(record.terminal == CALL_COMPLETION_REPLIED
		&& record.error == 0 && record.status == 42
		&& record.inline_length == 5
		&& memcmp(record.inline_bytes, "reply", 5) == 0);
	call_completion_record_t repeated;
	TEST_CHECK(call_completion_read(completion, &repeated) == 0
		&& memcmp(&record, &repeated, sizeof(record)) == 0);
	call_completion_put(completion);
	drain();
	return true;
}

static bool test_terminal_matrix(resource_account_t *account) {
	struct {
		bool (*complete)(call_completion_t *);
		call_completion_terminal_t terminal;
		int error;
	} cases[] = {
		{call_completion_cancel, CALL_COMPLETION_CANCELED, -ECANCELED},
		{call_completion_timeout, CALL_COMPLETION_TIMED_OUT, -ETIMEDOUT},
		{call_completion_server_dead, CALL_COMPLETION_SERVER_DEAD, -EPEERDEAD},
		{call_completion_server_dropped, CALL_COMPLETION_SERVER_DROPPED, -EPEERDEAD},
	};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(cases); i++) {
		call_completion_t *completion = NULL;
		TEST_CHECK(call_completion_create(account, &completion) == 0);
		TEST_CHECK(cases[i].complete(completion));
		TEST_CHECK(!call_completion_reply(completion, 1, NULL, 0));
		call_completion_record_t record;
		TEST_CHECK(call_completion_read(completion, &record) == 0
			&& record.terminal == cases[i].terminal
			&& record.error == cases[i].error);
		call_completion_put(completion);
		drain();
	}
	return true;
}

static bool test_reply_cancel_race(resource_account_t *account) {
	for(uint32_t iteration = 0; iteration < 64; iteration++) {
		call_completion_t *completion = NULL;
		TEST_CHECK(call_completion_create(account, &completion) == 0);
		volatile uint32_t start = 0;
		completion_race_t races[2] = {
			{completion, &start, true, false},
			{completion, &start, false, false},
		};
		pthread_t threads[2];
		for(uint32_t i = 0; i < 2; i++)
			TEST_CHECK(pthread_create(&threads[i], NULL, race_worker,
				&races[i]) == 0);
		atomic_store(&start, 1, ATOMIC_RELEASE);
		for(uint32_t i = 0; i < 2; i++)
			TEST_CHECK(pthread_join(threads[i], NULL) == 0);
		TEST_CHECK(races[0].won != races[1].won);
		call_completion_record_t record;
		TEST_CHECK(call_completion_read(completion, &record) == 0);
		TEST_CHECK(record.terminal == CALL_COMPLETION_REPLIED
			|| record.terminal == CALL_COMPLETION_CANCELED);
		call_completion_put(completion);
		drain();
	}
	return true;
}

static bool test_deadline_terminals(resource_account_t *account) {
	uint64_t baseline = usage(account, RESOURCE_DEADLINES);
	call_completion_t *timeout = NULL;
	TEST_CHECK(call_completion_create(account, &timeout) == 0);
	TEST_CHECK(call_completion_deadline_arm(timeout, 50) == 0);
	TEST_CHECK(usage(account, RESOURCE_DEADLINES) == baseline + 1);
	TEST_CHECK(deadline_process_expired(49) == 0);
	TEST_CHECK(deadline_process_expired(50) == 1);
	call_completion_record_t record;
	TEST_CHECK(call_completion_read(timeout, &record) == 0
		&& record.terminal == CALL_COMPLETION_TIMED_OUT
		&& record.error == -ETIMEDOUT);
	call_completion_put(timeout);
	drain();
	TEST_CHECK(usage(account, RESOURCE_DEADLINES) == baseline);

	call_completion_t *reply = NULL;
	TEST_CHECK(call_completion_create(account, &reply) == 0);
	TEST_CHECK(call_completion_deadline_arm(reply, 70) == 0);
	TEST_CHECK(call_completion_reply(reply, 9, NULL, 0));
	drain();
	TEST_CHECK(deadline_process_expired(70) == 0);
	TEST_CHECK(call_completion_read(reply, &record) == 0
		&& record.terminal == CALL_COMPLETION_REPLIED && record.status == 9);
	call_completion_put(reply);
	drain();
	TEST_CHECK(usage(account, RESOURCE_DEADLINES) == baseline);
	return true;
}

static bool test_deadline_waits_for_acceptance(resource_account_t *account) {
	uint64_t baseline = usage(account, RESOURCE_DEADLINES);
	call_completion_t *completion = NULL;
	TEST_CHECK(call_completion_create(account, &completion) == 0);
	TEST_CHECK(call_completion_deadline_reserve(completion, 60) == 0);
	TEST_CHECK(deadline_process_expired(60) == 0);
	TEST_CHECK(call_completion_pending(completion));
	TEST_CHECK(call_completion_accept_prepare(completion, 59));
	call_completion_accept(completion);
	TEST_CHECK(deadline_process_expired(60) == 1);
	call_completion_record_t record;
	TEST_CHECK(call_completion_read(completion, &record) == 0
		&& record.terminal == CALL_COMPLETION_TIMED_OUT);
	call_completion_put(completion);
	drain();
	TEST_CHECK(usage(account, RESOURCE_DEADLINES) == baseline);
	return true;
}

static bool test_duplicate_registrations(resource_account_t *account) {
	uint64_t baseline = usage(account, RESOURCE_DEADLINES);
	call_completion_t *deadline = NULL;
	TEST_CHECK(call_completion_create(account, &deadline) == 0);
	TEST_CHECK(call_completion_deadline_arm(deadline, 80) == 0);
	TEST_CHECK(call_completion_deadline_arm(deadline, 90) == -EALREADY);
	TEST_CHECK(usage(account, RESOURCE_DEADLINES) == baseline + 1);
	TEST_CHECK(deadline_process_expired(80) == 1);
	call_completion_record_t record;
	TEST_CHECK(call_completion_read(deadline, &record) == 0
		&& record.terminal == CALL_COMPLETION_TIMED_OUT);
	call_completion_put(deadline);
	drain();
	TEST_CHECK(usage(account, RESOURCE_DEADLINES) == baseline);

	process_t first = {0};
	process_t second = {0};
	kobject_init(&first.object, KOBJECT_TYPE_PROCESS, process_release);
	kobject_init(&second.object, KOBJECT_TYPE_PROCESS, process_release);
	lifetime_anchor_init(&first.lifetime_anchor, &first.object);
	lifetime_anchor_init(&second.lifetime_anchor, &second.object);
	call_completion_t *server = NULL;
	TEST_CHECK(call_completion_create(account, &server) == 0);
	TEST_CHECK(call_completion_server_binding_prepare(server, &first) == 0);
	TEST_CHECK(call_completion_server_binding_prepare(server, &second)
		== -EALREADY);
	TEST_CHECK(lifetime_anchor_seal(&first.lifetime_anchor));
	TEST_CHECK(lifetime_anchor_publish_death(&first.lifetime_anchor) == 0);
	TEST_CHECK(call_completion_pending(server));
	TEST_CHECK(call_completion_server_binding_precommit(server) == -EPEERDEAD);
	call_completion_server_binding_abort(server);
	TEST_CHECK(call_completion_server_binding_prepare(server, &second) == 0);
	TEST_CHECK(call_completion_server_binding_precommit(server) == 0);
	call_completion_server_binding_postcommit(server);
	TEST_CHECK(lifetime_anchor_seal(&second.lifetime_anchor));
	TEST_CHECK(lifetime_anchor_publish_death(&second.lifetime_anchor) == 0);
	TEST_CHECK(call_completion_read(server, &record) == 0
		&& record.terminal == CALL_COMPLETION_SERVER_DEAD);
	call_completion_put(server);
	drain();
	kobject_put(&first.object);
	kobject_put(&second.object);
	return true;
}

static bool test_server_lifetime(resource_account_t *account) {
	process_t server = {0};
	kobject_init(&server.object, KOBJECT_TYPE_PROCESS, process_release);
	lifetime_anchor_init(&server.lifetime_anchor, &server.object);
	call_completion_t *completion = NULL;
	TEST_CHECK(call_completion_create(account, &completion) == 0);
	TEST_CHECK(call_completion_server_binding_prepare(completion, &server) == 0);
	TEST_CHECK(call_completion_server_binding_precommit(completion) == 0);
	call_completion_server_binding_postcommit(completion);
	TEST_CHECK(lifetime_anchor_seal(&server.lifetime_anchor));
	TEST_CHECK(lifetime_anchor_publish_death(&server.lifetime_anchor) == 0);
	call_completion_record_t record;
	TEST_CHECK(call_completion_read(completion, &record) == 0
		&& record.terminal == CALL_COMPLETION_SERVER_DEAD
		&& lifetime_anchor_is_drained(&server.lifetime_anchor));
	call_completion_put(completion);
	drain();
	kobject_put(&server.object);
	return true;
}

static bool test_reply_authority_death(resource_account_t *account) {
	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(account, RESOURCE_ENDPOINT_FIXED_BYTES,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
			.queue_depth = 1,
			.maximum_inline_bytes = 1,
			.maximum_queued_inline_bytes = 1,
		}, &endpoint) == 0);
	capability_table_t caller;
	capability_table_t server;
	capability_table_init(&caller, 2);
	capability_table_init(&server, 2);

	call_completion_t *completion = NULL;
	TEST_CHECK(call_completion_create(account, &completion) == 0);
	capability_publication_transaction_t submit;
	capability_publication_init(&submit);
	TEST_CHECK(capability_publication_add_install(&submit, &caller,
		call_completion_kobject(completion),
		ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_MASK, 0) == 0);
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&submit, installs, futures) == 0);
	TEST_CHECK(endpoint_call_submit_prepared(endpoint, account,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_message_header_t){0},
		NULL, 0, completion, &submit) == 0);

	endpoint_call_receive_transaction_t receive;
	endpoint_call_receive_result_t result;
	TEST_CHECK(endpoint_call_receive_prepare(endpoint, &server, 0,
		ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_MASK, CAP_ENTRY_REVOCABLE,
		&receive, &result) == 0);
	TEST_CHECK(endpoint_call_receive_commit(&receive) == 0);
	TEST_CHECK(capability_revoke(&server, result.reply_handle) == 0);
	call_completion_record_t record;
	TEST_CHECK(call_completion_read(completion, &record) == 0
		&& record.terminal == CALL_COMPLETION_SERVER_DROPPED
		&& record.error == -EPEERDEAD);

	capability_table_destroy(&server);
	capability_table_destroy(&caller);
	call_completion_put(completion);
	endpoint_put(endpoint);
	drain();
	return true;
}

typedef struct committing_death_publish {
	process_t *server;
	call_completion_t *completion;
	bool sealed;
	uint32_t death_count;
	bool pending_during_publish;
} committing_death_publish_t;

static void publish_committing_server_death(void *context) {
	committing_death_publish_t *publish = context;
	publish->sealed = lifetime_anchor_seal(&publish->server->lifetime_anchor);
	publish->death_count = lifetime_anchor_publish_death(
		&publish->server->lifetime_anchor);
	publish->pending_during_publish = call_completion_pending(
		publish->completion);
}

static bool test_committing_server_death(resource_account_t *account) {
	process_t server_process = {0};
	kobject_init(&server_process.object, KOBJECT_TYPE_PROCESS, process_release);
	lifetime_anchor_init(&server_process.lifetime_anchor, &server_process.object);
	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(account, RESOURCE_ENDPOINT_FIXED_BYTES,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
			.queue_depth = 1,
			.maximum_inline_bytes = 1,
			.maximum_queued_inline_bytes = 1,
		}, &endpoint) == 0);
	capability_table_t caller;
	capability_table_t server;
	capability_table_init(&caller, 2);
	capability_table_init(&server, 2);
	call_completion_t *completion = NULL;
	TEST_CHECK(call_completion_create(account, &completion) == 0);
	capability_publication_transaction_t submit;
	capability_publication_init(&submit);
	TEST_CHECK(capability_publication_add_install(&submit, &caller,
		call_completion_kobject(completion),
		ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_MASK, 0) == 0);
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&submit, installs, futures) == 0);
	TEST_CHECK(endpoint_call_submit_prepared(endpoint, account,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_message_header_t){0}, NULL, 0,
		completion, &submit) == 0);
	endpoint_call_receive_transaction_t receive;
	endpoint_call_receive_result_t result;
	TEST_CHECK(endpoint_call_receive_prepare(endpoint, &server, 0,
		ZERO_EXPERIMENTAL_CALL_REPLY_RIGHT_MASK, CAP_ENTRY_REVOCABLE,
		&receive, &result) == 0);
	TEST_CHECK(endpoint_call_receive_bind_server(&receive, &server_process) == 0);
	committing_death_publish_t publish = {
		.server = &server_process,
		.completion = completion,
	};
	TEST_CHECK(endpoint_call_receive_commit_phased(&receive,
		publish_committing_server_death, &publish) == 0);
	TEST_CHECK(publish.sealed && publish.death_count == 0
		&& publish.pending_during_publish);
	call_completion_record_t record;
	TEST_CHECK(call_completion_read(completion, &record) == 0
		&& record.terminal == CALL_COMPLETION_SERVER_DEAD
		&& record.error == -EPEERDEAD);
	endpoint_inspect_t inspect;
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0
		&& inspect.queue_count == 0);
	capability_table_destroy(&server);
	capability_table_destroy(&caller);
	call_completion_put(completion);
	endpoint_put(endpoint);
	kobject_put(&server_process.object);
	drain();
	return true;
}

static bool test_public_receive_publication_rollback(
		resource_account_t *account) {
	process_t server = {0};
	kobject_init(&server.object, KOBJECT_TYPE_PROCESS, process_release);
	lifetime_anchor_init(&server.lifetime_anchor, &server.object);
	process_state_store(&server, PROCESS_ACTIVE);
	server.resource_account = account;
	capability_table_init(&server.capabilities, 8);
	capability_table_bind_resource_account(&server.capabilities, account,
		RESOURCE_CAP_ENTRIES);

	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(account, RESOURCE_ENDPOINT_FIXED_BYTES,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
			.queue_depth = 1,
			.maximum_inline_bytes = 8,
			.maximum_queued_inline_bytes = 8,
		}, &endpoint) == 0);
	cap_handle_t endpoint_handle = CAP_HANDLE_INVALID;
	TEST_CHECK(capability_install(&server.capabilities,
		endpoint_kobject(endpoint),
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE | CAP_RIGHT_CLOSE,
		0, &endpoint_handle) == 0);

	call_completion_t *completion = NULL;
	TEST_CHECK(call_completion_create(account, &completion) == 0);
	capability_publication_transaction_t submit;
	capability_publication_init(&submit);
	TEST_CHECK(capability_publication_add_install(&submit,
		&server.capabilities, call_completion_kobject(completion),
		ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_MASK, 0) == 0);
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&submit, installs, futures) == 0);
	TEST_CHECK(endpoint_call_submit_prepared(endpoint, account,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_message_header_t) {
			.user_cookie = 31,
			.opcode = 32,
		}, "call", 4, completion, &submit) == 0);
	uint64_t capability_baseline = usage(account, RESOURCE_CAP_ENTRIES);

	uint8_t receive_storage[72] = {0};
	zero_experimental_call_receive_descriptor_t *receive
		= (void *)receive_storage;
	*receive = (zero_experimental_call_receive_descriptor_t) {
		.size = sizeof(receive_storage),
		.version = ZERO_EXPERIMENTAL_CALL_ABI_EPOCH,
		.inline_capacity = 4,
		.inline_offset = ZERO_EXPERIMENTAL_CALL_RECEIVE_DESCRIPTOR_SIZE,
	};
	uint8_t original_storage[sizeof(receive_storage)];
	memcpy(original_storage, receive_storage, sizeof(original_storage));
	output_prepare_error = -EPERM;
	TEST_CHECK(call_capability_receive_syscall(&server, endpoint_handle,
		(uintptr_t)receive) == -EFAULT);
	TEST_CHECK(memcmp(receive_storage, original_storage,
		sizeof(receive_storage)) == 0);
	endpoint_inspect_t inspect;
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0
		&& inspect.queue_count == 1 && inspect.queued_inline_bytes == 4);
	int receive_ret = call_capability_receive_syscall(&server, endpoint_handle,
		(uintptr_t)receive);
	TEST_CHECK(receive_ret == -EOBJCLOSED);
	TEST_CHECK(memcmp(receive_storage, original_storage,
		sizeof(receive_storage)) == 0);
	TEST_CHECK(usage(account, RESOURCE_CAP_ENTRIES) == capability_baseline);
	TEST_CHECK(endpoint_inspect(endpoint, &inspect) == 0
		&& inspect.queue_count == 1 && inspect.queued_inline_bytes == 4);
	TEST_CHECK(call_completion_pending(completion));

	TEST_CHECK(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_RECEIVE) == 0);
	call_completion_record_t record;
	TEST_CHECK(call_completion_read(completion, &record) == 0
		&& record.terminal == CALL_COMPLETION_SERVER_DEAD
		&& record.error == -EPEERDEAD);
	capability_table_destroy(&server.capabilities);
	call_completion_put(completion);
	endpoint_put(endpoint);
	kobject_put(&server.object);
	drain();
	return true;
}

/*
 * DATAGRAM 接收路径遇到 CALL kind 的消息必须按 kind 拒绝（EBADKIND），
 * 而不是把它当普通 datagram 交付。
 */
static bool test_datagram_receive_rejects_call_message(
		resource_account_t *account) {
	process_t server = {0};
	kobject_init(&server.object, KOBJECT_TYPE_PROCESS, process_release);
	lifetime_anchor_init(&server.lifetime_anchor, &server.object);
	process_state_store(&server, PROCESS_ACTIVE);
	server.resource_account = account;
	capability_table_init(&server.capabilities, 8);
	capability_table_bind_resource_account(&server.capabilities, account,
		RESOURCE_CAP_ENTRIES);

	endpoint_t *endpoint = NULL;
	TEST_CHECK(endpoint_create(account, RESOURCE_ENDPOINT_FIXED_BYTES,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_limits_t) {
			.queue_depth = 1,
			.maximum_inline_bytes = 8,
			.maximum_queued_inline_bytes = 8,
		}, &endpoint) == 0);
	cap_handle_t endpoint_handle = CAP_HANDLE_INVALID;
	TEST_CHECK(capability_install(&server.capabilities,
		endpoint_kobject(endpoint),
		ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE | CAP_RIGHT_CLOSE,
		0, &endpoint_handle) == 0);

	call_completion_t *completion = NULL;
	TEST_CHECK(call_completion_create(account, &completion) == 0);
	capability_publication_transaction_t submit;
	capability_publication_init(&submit);
	TEST_CHECK(capability_publication_add_install(&submit,
		&server.capabilities, call_completion_kobject(completion),
		ZERO_EXPERIMENTAL_CALL_COMPLETION_RIGHT_MASK, 0) == 0);
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&submit, installs,
		futures) == 0);
	TEST_CHECK(endpoint_call_submit_prepared(endpoint, account,
		RESOURCE_QUEUED_MESSAGE_BYTES, &(endpoint_message_header_t) {
			.user_cookie = 31,
			.opcode = 32,
		}, "call", 4, completion, &submit) == 0);

	/* ring 里现在是一条 CALL 消息；datagram 接收必须按 kind 拒绝它。 */
	char payload[8];
	uint32_t length = 0;
	endpoint_message_header_t header;
	TEST_CHECK(endpoint_receive(endpoint, payload, sizeof(payload), &header,
		&length) == -EBADKIND);

	TEST_CHECK(endpoint_shutdown(endpoint, ENDPOINT_SHUTDOWN_RECEIVE) == 0);
	capability_table_destroy(&server.capabilities);
	call_completion_put(completion);
	endpoint_put(endpoint);
	kobject_put(&server.object);
	drain();
	return true;
}

bool call_completion_test(void) {
	allocations = 0;
	frees = 0;
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
	});
	deadline_set_test_backend(&(deadline_test_backend_t) {
		.lock = deadline_lock,
		.unlock = deadline_unlock,
	});
	endpoint_set_test_backend(&(endpoint_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
		.lock = endpoint_lock,
		.unlock = endpoint_unlock,
	});
	capability_set_test_backend(&(capability_test_backend_t) {
		.allocate = capability_host_allocate,
		.free = capability_host_free,
		.lock = capability_host_lock,
		.unlock = capability_host_unlock,
	});
	user_copy_set_test_backend(&(user_copy_test_backend_t) {
		.copy_from = user_copy_from,
		.copy_to = user_copy_to,
	});
	user_output_transaction_set_test_backend(
		&(user_output_transaction_test_backend_t) {
			.prepare = output_prepare,
			.publish_span = output_publish_span,
			.release = output_release,
		});
	call_capability_set_test_backend(&(call_capability_test_backend_t) {
		.allocate = test_allocate,
		.free = test_free,
		.receive_before_commit = publication_fault_before_commit,
	});
	address_space_set_test_user_range_backend(
		&(address_space_test_user_range_backend_t) {
			.stabilize = publication_fault_stabilize,
			.release = publication_fault_release,
		});
	deadline_init();
	resource_account_t account;
	TEST_CHECK(account_init(&account));
	TEST_CHECK(test_reply_and_read(&account));
	TEST_CHECK(test_terminal_matrix(&account));
	TEST_CHECK(test_reply_cancel_race(&account));
	TEST_CHECK(test_deadline_terminals(&account));
	TEST_CHECK(test_deadline_waits_for_acceptance(&account));
	TEST_CHECK(test_duplicate_registrations(&account));
	TEST_CHECK(test_server_lifetime(&account));
	TEST_CHECK(test_reply_authority_death(&account));
	TEST_CHECK(test_committing_server_death(&account));
	TEST_CHECK(test_public_receive_publication_rollback(&account));
	TEST_CHECK(test_datagram_receive_rejects_call_message(&account));
	drain();
	TEST_CHECK(wait_operation_pending() == 0 && allocations == frees);
	resource_account_release(&account);
	address_space_set_test_user_range_backend(NULL);
	call_capability_set_test_backend(NULL);
	user_output_transaction_set_test_backend(NULL);
	user_copy_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	endpoint_set_test_backend(NULL);
	wait_operation_set_test_backend(NULL);
	deadline_set_test_backend(NULL);
	return true;
}
