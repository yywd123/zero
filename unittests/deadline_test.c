#include <pthread.h>

#include <kernel/deadline.h>
#include <kernel/wait.h>

#include "test.h"

typedef struct {
	wait_registration_t *registration;
	uint32_t callbacks;
	uint64_t generation;
} deadline_record_t;

static void count_expire(void *context, uint64_t generation) {
	(void)generation;
	(*(uint32_t *)context)++;
}

static pthread_mutex_t deadline_mutex = PTHREAD_MUTEX_INITIALIZER;

static void deadline_test_lock(void) {
	(void)pthread_mutex_lock(&deadline_mutex);
}

static void deadline_test_unlock(void) {
	(void)pthread_mutex_unlock(&deadline_mutex);
}

static void deadline_record_expire(void *context, uint64_t generation) {
	deadline_record_t *record = context;
	record->callbacks++;
	record->generation = generation;
	(void)wait_registration_win(record->registration, generation,
		WAIT_RESULT_TIMEOUT);
}

static bool deadline_prepare(wait_registration_t *registration,
		uint64_t *generation) {
	wait_registration_init(registration);
	TEST_CHECK(wait_registration_prepare(registration, generation) == 0);
	TEST_CHECK(wait_registration_require_cleanup(registration, *generation,
		WAIT_CLEANUP_DEADLINE));
	TEST_CHECK(wait_registration_arm(registration, *generation, NULL));
	return true;
}

static bool deadline_finish(wait_registration_t *registration,
		uint64_t generation) {
	TEST_CHECK(wait_registration_begin_cleanup(registration, generation));
	TEST_CHECK(wait_registration_claim_cleanup(registration, generation,
		WAIT_CLEANUP_DEADLINE) == WAIT_CLEANUP_DEADLINE);
	TEST_CHECK(wait_registration_complete_cleanup(registration, generation,
		WAIT_CLEANUP_DEADLINE));
	TEST_CHECK(wait_registration_claim_cleanup(registration, generation,
		WAIT_CLEANUP_SCHEDULER) == WAIT_CLEANUP_SCHEDULER);
	TEST_CHECK(wait_registration_complete_cleanup(registration, generation,
		WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(registration, generation));
	return true;
}

static bool test_timeout_wins(void) {
	wait_registration_t registration;
	uint64_t generation;
	TEST_CHECK(deadline_prepare(&registration, &generation));
	deadline_node_t node;
	deadline_node_init(&node);
	deadline_record_t record = {&registration, 0, 0};
	TEST_CHECK(deadline_attach(&node, 50, generation, deadline_record_expire,
		&record) == 0);
	TEST_CHECK(deadline_process_expired(49) == 0);
	TEST_CHECK(deadline_process_expired(50) == 1);
	TEST_CHECK(record.callbacks == 1 && record.generation == generation);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_TIMEOUT);
	TEST_CHECK(!deadline_detach(&node, generation));
	TEST_CHECK(deadline_finish(&registration, generation));
	return true;
}

static bool test_condition_and_cancel_beat_timeout(void) {
	const wait_result_t winners[] = {
		WAIT_RESULT_CONDITION,
		WAIT_RESULT_CANCELED,
	};
	for(size_t i = 0; i < TEST_ARRAY_SIZE(winners); ++i) {
		wait_registration_t registration;
		uint64_t generation;
		TEST_CHECK(deadline_prepare(&registration, &generation));
		deadline_node_t node;
		deadline_node_init(&node);
		deadline_record_t record = {&registration, 0, 0};
		TEST_CHECK(deadline_attach(&node, 10, generation,
			deadline_record_expire, &record) == 0);
		TEST_CHECK(wait_registration_win(&registration, generation, winners[i]));
		TEST_CHECK(deadline_process_expired(10) == 1);
		TEST_CHECK(record.callbacks == 1);
		TEST_CHECK(wait_registration_result(&registration, generation)
			== winners[i]);
		TEST_CHECK(deadline_finish(&registration, generation));
	}
	return true;
}

static bool test_detach_and_stale_generation(void) {
	wait_registration_t registration;
	uint64_t first;
	TEST_CHECK(deadline_prepare(&registration, &first));
	deadline_node_t node;
	deadline_node_init(&node);
	deadline_record_t record = {&registration, 0, 0};
	TEST_CHECK(deadline_attach(&node, 20, first, deadline_record_expire,
		&record) == 0);
	TEST_CHECK(!deadline_detach(&node, first + 1));
	TEST_CHECK(deadline_detach(&node, first));
	TEST_CHECK(!deadline_detach(&node, first));
	TEST_CHECK(deadline_process_expired(20) == 0);
	TEST_CHECK(record.callbacks == 0);
	TEST_CHECK(wait_registration_win(&registration, first,
		WAIT_RESULT_CONDITION));
	TEST_CHECK(deadline_finish(&registration, first));

	uint64_t second;
	TEST_CHECK(wait_registration_prepare(&registration, &second) == 0);
	TEST_CHECK(second == first + 1);
	TEST_CHECK(wait_registration_require_cleanup(&registration, second,
		WAIT_CLEANUP_DEADLINE));
	TEST_CHECK(wait_registration_arm(&registration, second, NULL));
	TEST_CHECK(deadline_attach(&node, 30, second, deadline_record_expire,
		&record) == 0);
	deadline_record_expire(&record, first);
	TEST_CHECK(wait_registration_result(&registration, second)
		== WAIT_RESULT_NONE);
	TEST_CHECK(deadline_process_expired(30) == 1);
	TEST_CHECK(wait_registration_result(&registration, second)
		== WAIT_RESULT_TIMEOUT);
	TEST_CHECK(deadline_finish(&registration, second));
	return true;
}

static bool test_expiration_budget(void) {
	deadline_node_t nodes[3];
	uint32_t callbacks = 0;
	for(uint32_t i = 0; i < TEST_ARRAY_SIZE(nodes); i++) {
		deadline_node_init(&nodes[i]);
		TEST_CHECK(deadline_attach(&nodes[i], 40, i + 1, count_expire,
			&callbacks) == 0);
	}
	bool more = false;
	TEST_CHECK(deadline_process_expired_budget(40, 2, &more) == 2);
	TEST_CHECK(callbacks == 2 && more);
	TEST_CHECK(deadline_process_expired_budget(40, 2, &more) == 1);
	TEST_CHECK(callbacks == 3 && !more);
	return true;
}

static bool test_reserve_activate(void) {
	deadline_node_t node;
	deadline_node_init(&node);
	uint32_t callbacks = 0;
	TEST_CHECK(deadline_reserve(&node, 12, 1, count_expire, &callbacks) == 0);
	TEST_CHECK(deadline_process_expired(12) == 0 && callbacks == 0);
	TEST_CHECK(deadline_accept(&node, 1, 11));
	TEST_CHECK(deadline_try_activate(&node, 1));
	TEST_CHECK(deadline_process_expired(12) == 1 && callbacks == 1);

	deadline_node_init(&node);
	TEST_CHECK(deadline_reserve(&node, 13, 2, count_expire, &callbacks) == 0);
	TEST_CHECK(deadline_try_detach(&node, 2));
	TEST_CHECK(!deadline_try_activate(&node, 2));
	TEST_CHECK(deadline_process_expired(13) == 0 && callbacks == 1);

	deadline_node_init(&node);
	TEST_CHECK(deadline_reserve(&node, 14, 3, count_expire, &callbacks) == 0);
	TEST_CHECK(!deadline_accept(&node, 3, 14));
	TEST_CHECK(deadline_try_detach(&node, 3));
	return true;
}

bool deadline_test(void) {
	deadline_test_backend_t backend = {
		.lock = deadline_test_lock,
		.unlock = deadline_test_unlock,
	};
	deadline_set_test_backend(&backend);
	deadline_init();
	TEST_CHECK(deadline_attach(NULL, 1, 1, deadline_record_expire, NULL)
		== -EINVAL);
	deadline_node_t infinite;
	deadline_node_init(&infinite);
	TEST_CHECK(deadline_attach(&infinite, UINT64_MAX, 1,
		deadline_record_expire, NULL) == -EINVAL);
	TEST_CHECK(test_timeout_wins());
	TEST_CHECK(test_condition_and_cancel_beat_timeout());
	TEST_CHECK(test_detach_and_stale_generation());
	TEST_CHECK(test_expiration_budget());
	TEST_CHECK(test_reserve_activate());
	deadline_set_test_backend(NULL);
	return true;
}
