#include <pthread.h>

#include <kernel/wait.h>

#include "test.h"

typedef struct {
	wait_registration_t *registration;
	uint64_t generation;
	wait_result_t result;
	uint32_t *start;
	bool won;
} winner_argument_t;

typedef struct {
	uint32_t wakes;
	uint64_t generation;
} token_wake_record_t;

typedef struct {
	uint32_t calls;
	uint64_t generation;
} cleanup_record_t;

typedef struct {
	wait_registration_t *registration;
	uint64_t generation;
	uint32_t *start;
	uint32_t *owners;
	cleanup_record_t *record;
} cleanup_argument_t;

typedef struct {
	wait_registration_t *registration;
	uint64_t generation;
	uint32_t *start;
	bool aborted;
} abort_argument_t;

static void token_wake_record(void *context, uint64_t generation) {
	token_wake_record_t *record = context;
	record->wakes++;
	record->generation = generation;
}

static void cleanup_record(void *context, uint64_t generation) {
	cleanup_record_t *record = context;
	record->calls++;
	record->generation = generation;
}

static void *winner_worker(void *opaque) {
	winner_argument_t *argument = opaque;
	while(!atomic_load(argument->start, ATOMIC_ACQUIRE)) { }
	argument->won = wait_registration_win(argument->registration,
		argument->generation, argument->result);
	return NULL;
}

static void *cleanup_worker(void *opaque) {
	cleanup_argument_t *argument = opaque;
	while(!atomic_load(argument->start, ATOMIC_ACQUIRE)) { }
	if(wait_registration_begin_cleanup(argument->registration,
			argument->generation)) {
		atomic_add_fetch(argument->owners, 1, ATOMIC_RELAXED);
		(void)wait_registration_run_cleanup(argument->registration,
			argument->generation, WAIT_CLEANUP_SOURCE, cleanup_record,
			argument->record);
		uint32_t scheduler = wait_registration_claim_cleanup(
			argument->registration, argument->generation,
			WAIT_CLEANUP_SCHEDULER);
		if(scheduler)
			(void)wait_registration_complete_cleanup(argument->registration,
				argument->generation, scheduler);
		(void)wait_registration_consume(argument->registration,
			argument->generation);
	} else {
		while(wait_registration_state(argument->registration)
				!= WAIT_REGISTRATION_CONSUMED) { }
	}
	return NULL;
}

static void *abort_worker(void *opaque) {
	abort_argument_t *argument = opaque;
	while(!atomic_load(argument->start, ATOMIC_ACQUIRE)) { }
	argument->aborted = wait_registration_abort_prepare(argument->registration,
		argument->generation);
	return NULL;
}

static bool test_cancel_before_bind(void) {
	wait_token_t token;
	wait_token_init(&token);
	TEST_CHECK(wait_token_cancel(&token) == 0);
	TEST_CHECK(wait_token_bind(&token) == -ECANCELED);
	TEST_CHECK(wait_token_cancel(&token) == -EALREADY);
	TEST_CHECK(wait_token_state(&token) == WAIT_TOKEN_CANCELED);
	TEST_CHECK(wait_token_consume(&token));
	TEST_CHECK(wait_token_state(&token) == WAIT_TOKEN_CONSUMED);
	TEST_CHECK(wait_token_bind(&token) == -EALREADY);

	wait_token_t pre_canceled;
	wait_token_init(&pre_canceled);
	TEST_CHECK(wait_token_cancel(&pre_canceled) == 0);
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	TEST_CHECK(wait_token_link_registration(&pre_canceled, &registration,
		generation, NULL, NULL, NULL, NULL) == -ECANCELED);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_NONE);
	TEST_CHECK(wait_registration_abort_prepare(&registration, generation));
	return true;
}

static bool test_exactly_one_winner(void) {
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	TEST_CHECK(wait_registration_arm(&registration, generation, NULL));
	uint32_t start = 0;
	winner_argument_t arguments[] = {
		{&registration, generation, WAIT_RESULT_CONDITION, &start, false},
		{&registration, generation, WAIT_RESULT_TIMEOUT, &start, false},
	};
	pthread_t workers[TEST_ARRAY_SIZE(arguments)];
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); ++i)
		TEST_CHECK(pthread_create(&workers[i], NULL, winner_worker,
			&arguments[i]) == 0);
	atomic_store(&start, 1, ATOMIC_RELEASE);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); ++i)
		TEST_CHECK(pthread_join(workers[i], NULL) == 0);
	TEST_CHECK(arguments[0].won != arguments[1].won);
	wait_result_t result = wait_registration_result(&registration, generation);
	TEST_CHECK(result == WAIT_RESULT_CONDITION || result == WAIT_RESULT_TIMEOUT);
	TEST_CHECK(result == (arguments[0].won ? arguments[0].result
		: arguments[1].result));
	return true;
}

static bool test_wake_before_switch_registration(void) {
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	TEST_CHECK(wait_registration_arm(&registration, generation, NULL));
	TEST_CHECK(wait_registration_win(&registration, generation,
		WAIT_RESULT_CONDITION));
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_CONDITION);
	TEST_CHECK(!wait_registration_win(&registration, generation,
		WAIT_RESULT_TIMEOUT));
	TEST_CHECK(wait_registration_begin_cleanup(&registration, generation));
	TEST_CHECK(!wait_registration_begin_cleanup(&registration, generation));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, generation,
		WAIT_CLEANUP_SCHEDULER) == WAIT_CLEANUP_SCHEDULER);
	TEST_CHECK(wait_registration_complete_cleanup(&registration, generation,
		WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(&registration, generation));
	return true;
}

static bool test_prepare_abort_releases_ownership(void) {
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t first;
	TEST_CHECK(wait_registration_prepare(&registration, &first) == 0);
	TEST_CHECK(wait_registration_abort_prepare(&registration, first));
	TEST_CHECK(!wait_registration_abort_prepare(&registration, first));
	uint64_t second;
	TEST_CHECK(wait_registration_prepare(&registration, &second) == 0);
	TEST_CHECK(second == first + 1);
	return true;
}

static bool test_generation_aba_and_cleanup(void) {
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t first;
	TEST_CHECK(wait_registration_prepare(&registration, &first) == 0);
	TEST_CHECK(wait_registration_arm(&registration, first, NULL));
	TEST_CHECK(wait_registration_win(&registration, first,
		WAIT_RESULT_CONDITION));
	TEST_CHECK(wait_registration_begin_cleanup(&registration, first));
	uint32_t requested = WAIT_CLEANUP_SOURCE | WAIT_CLEANUP_DEADLINE;
	TEST_CHECK(wait_registration_claim_cleanup(&registration, first, requested)
		== 0);
	TEST_CHECK(wait_registration_claim_cleanup(&registration, first,
		WAIT_CLEANUP_SCHEDULER) == WAIT_CLEANUP_SCHEDULER);
	TEST_CHECK(wait_registration_complete_cleanup(&registration, first,
		WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, first, requested)
		== 0);
	TEST_CHECK(wait_registration_consume(&registration, first));
	uint64_t second;
	TEST_CHECK(wait_registration_prepare(&registration, &second) == 0);
	TEST_CHECK(second == first + 1);
	TEST_CHECK(wait_registration_arm(&registration, second, NULL));
	TEST_CHECK(!wait_registration_win(&registration, first,
		WAIT_RESULT_TIMEOUT));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, first,
		WAIT_CLEANUP_SOURCE) == 0);
	TEST_CHECK(wait_registration_win(&registration, second,
		WAIT_RESULT_REVOKED));
	TEST_CHECK(wait_registration_result(&registration, second)
		== WAIT_RESULT_REVOKED);
	TEST_CHECK(wait_registration_begin_cleanup(&registration, second));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, second,
		WAIT_CLEANUP_SCHEDULER) == WAIT_CLEANUP_SCHEDULER);
	TEST_CHECK(wait_registration_complete_cleanup(&registration, second,
		WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(&registration, second));
	atomic_store(&registration.generation_state,
		WAIT_REGISTRATION_GENERATION_MAX << 16, ATOMIC_RELAXED);
	TEST_CHECK(wait_registration_prepare(&registration, &second) == -EOVERFLOW);
	return true;
}

static bool test_condition_retry_keeps_token_bound(void) {
	wait_registration_t registration;
	wait_token_t token;
	wait_registration_init(&registration);
	wait_token_init(&token);
	TEST_CHECK(wait_token_bind(&token) == 0);
	uint64_t first;
	TEST_CHECK(wait_registration_prepare(&registration, &first) == 0);
	TEST_CHECK(wait_token_link_registration(&token, &registration, first,
		NULL, NULL, NULL, NULL) == 0);
	TEST_CHECK(wait_registration_arm(&registration, first, &token));
	TEST_CHECK(wait_registration_win(&registration, first,
		WAIT_RESULT_CONDITION));
	TEST_CHECK(wait_token_state(&token) == WAIT_TOKEN_BOUND);
	TEST_CHECK(wait_registration_begin_cleanup(&registration, first));
	TEST_CHECK(wait_token_unlink_registration(&token, &registration, first));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, first,
		WAIT_CLEANUP_TOKEN) == WAIT_CLEANUP_TOKEN);
	TEST_CHECK(wait_registration_complete_cleanup(&registration, first,
		WAIT_CLEANUP_TOKEN));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, first,
		WAIT_CLEANUP_SCHEDULER) == WAIT_CLEANUP_SCHEDULER);
	TEST_CHECK(wait_registration_complete_cleanup(&registration, first,
		WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(&registration, first));
	uint64_t second;
	TEST_CHECK(wait_registration_prepare(&registration, &second) == 0);
	TEST_CHECK(wait_token_link_registration(&token, &registration, second,
		NULL, NULL, NULL, NULL) == 0);
	TEST_CHECK(wait_registration_arm(&registration, second, &token));
	TEST_CHECK(wait_token_cancel(&token) == 0);
	TEST_CHECK(wait_token_state(&token) == WAIT_TOKEN_CANCELED);
	TEST_CHECK(wait_registration_result(&registration, second)
		== WAIT_RESULT_CANCELED);
	TEST_CHECK(!wait_registration_win(&registration, second,
		WAIT_RESULT_CONDITION));
	TEST_CHECK(!wait_token_consume(&token));
	TEST_CHECK(wait_token_unlink_registration(&token, &registration, second));
	TEST_CHECK(wait_token_consume(&token));
	return true;
}

static bool test_token_cancel_wakes_winner(void) {
	wait_registration_t registration;
	wait_token_t token;
	wait_registration_init(&registration);
	wait_token_init(&token);
	TEST_CHECK(wait_token_bind(&token) == 0);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	token_wake_record_t record = {0};
	TEST_CHECK(wait_token_link_registration(&token, &registration, generation,
		token_wake_record, &record, NULL, NULL) == 0);
	TEST_CHECK(wait_registration_arm(&registration, generation, &token));
	TEST_CHECK(wait_token_cancel(&token) == 0);
	TEST_CHECK(record.wakes == 1 && record.generation == generation);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_CANCELED);
	TEST_CHECK(wait_registration_begin_cleanup(&registration, generation));
	TEST_CHECK(wait_token_unlink_registration(&token, &registration, generation));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, generation,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER)
		== (WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_complete_cleanup(&registration, generation,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(&registration, generation));
	TEST_CHECK(wait_token_consume(&token));
	return true;
}

static bool test_thread_death_cleanup_is_idempotent(void) {
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	uint32_t external = WAIT_CLEANUP_SOURCE | WAIT_CLEANUP_DEADLINE;
	TEST_CHECK(wait_registration_require_cleanup(&registration, generation,
		external));
	TEST_CHECK(wait_registration_arm(&registration, generation, NULL));
	TEST_CHECK(wait_registration_win(&registration, generation,
		WAIT_RESULT_THREAD_DEATH));
	TEST_CHECK(wait_registration_begin_cleanup(&registration, generation));
	cleanup_record_t record = {0};
	TEST_CHECK(wait_registration_run_cleanup(&registration, generation, external,
		cleanup_record, &record) == external);
	TEST_CHECK(record.calls == 1 && record.generation == generation);
	TEST_CHECK(wait_registration_run_cleanup(&registration, generation, external,
		cleanup_record, &record) == 0);
	TEST_CHECK(record.calls == 1);
	TEST_CHECK(wait_registration_claim_cleanup(&registration, generation,
		WAIT_CLEANUP_SCHEDULER) == WAIT_CLEANUP_SCHEDULER);
	TEST_CHECK(wait_registration_complete_cleanup(&registration, generation,
		WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(&registration, generation));
	return true;
}

static bool test_finish_termination_cleanup_has_one_owner(void) {
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	TEST_CHECK(wait_registration_require_cleanup(&registration, generation,
		WAIT_CLEANUP_SOURCE));
	TEST_CHECK(wait_registration_arm(&registration, generation, NULL));
	TEST_CHECK(wait_registration_win(&registration, generation,
		WAIT_RESULT_CONDITION));
	uint32_t start = 0;
	uint32_t owners = 0;
	cleanup_record_t record = {0};
	cleanup_argument_t arguments[] = {
		{&registration, generation, &start, &owners, &record},
		{&registration, generation, &start, &owners, &record},
	};
	pthread_t workers[TEST_ARRAY_SIZE(arguments)];
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); i++)
		TEST_CHECK(pthread_create(&workers[i], NULL, cleanup_worker,
			&arguments[i]) == 0);
	atomic_store(&start, 1, ATOMIC_RELEASE);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); i++)
		TEST_CHECK(pthread_join(workers[i], NULL) == 0);
	TEST_CHECK(owners == 1);
	TEST_CHECK(record.calls == 1 && record.generation == generation);
	TEST_CHECK(!wait_registration_begin_cleanup(&registration, generation));
	return true;
}

static bool test_prepare_abort_has_one_owner(void) {
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	uint32_t start = 0;
	abort_argument_t arguments[] = {
		{&registration, generation, &start, false},
		{&registration, generation, &start, false},
	};
	pthread_t workers[TEST_ARRAY_SIZE(arguments)];
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); i++)
		TEST_CHECK(pthread_create(&workers[i], NULL, abort_worker,
			&arguments[i]) == 0);
	atomic_store(&start, 1, ATOMIC_RELEASE);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); i++)
		TEST_CHECK(pthread_join(workers[i], NULL) == 0);
	TEST_CHECK(arguments[0].aborted != arguments[1].aborted);
	TEST_CHECK(wait_registration_state(&registration)
		== WAIT_REGISTRATION_CONSUMED);
	return true;
}

bool wait_test(void) {
	TEST_CHECK(test_cancel_before_bind());
	TEST_CHECK(test_exactly_one_winner());
	TEST_CHECK(test_wake_before_switch_registration());
	TEST_CHECK(test_prepare_abort_releases_ownership());
	TEST_CHECK(test_generation_aba_and_cleanup());
	TEST_CHECK(test_condition_retry_keeps_token_bound());
	TEST_CHECK(test_token_cancel_wakes_winner());
	TEST_CHECK(test_thread_death_cleanup_is_idempotent());
	TEST_CHECK(test_finish_termination_cleanup_has_one_owner());
	TEST_CHECK(test_prepare_abort_has_one_owner());
	return true;
}
