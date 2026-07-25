#include <stdlib.h>

#include <kernel/wait_token.h>

#include "test.h"

static size_t wait_tokens_allocated;
static size_t wait_tokens_released;

void *wait_token_host_allocate(size_t size) {
	void *allocation = calloc(1, size);
	if(allocation) wait_tokens_allocated++;
	return allocation;
}

void wait_token_host_free(void *allocation) {
	wait_tokens_released++;
	free(allocation);
}

static bool test_wait_token_lifecycle(void) {
	wait_token_object_t *object = NULL;
	TEST_CHECK(wait_token_object_create(NULL) == -EINVAL);
	TEST_CHECK(wait_token_object_create(&object) == 0);
	TEST_CHECK(object != NULL);
	TEST_CHECK(object->object.type == KOBJECT_TYPE_WAIT_TOKEN);
	TEST_CHECK(object->object.strong_refs == 1);
	wait_token_state_t state;
	TEST_CHECK(wait_token_object_get_state(object, &state) == 0);
	TEST_CHECK(state == WAIT_TOKEN_IDLE);

	TEST_CHECK(kobject_try_get(&object->object));
	TEST_CHECK(wait_token_object_close(object) == 0);
	TEST_CHECK(object->object.lifecycle == KOBJECT_CLOSING);
	TEST_CHECK(wait_token_state(&object->token) == WAIT_TOKEN_IDLE);
	TEST_CHECK(wait_token_object_cancel(object) == -EPIPE);
	TEST_CHECK(wait_token_object_bind(object) == -EPIPE);
	TEST_CHECK(wait_token_object_close(object) == -EPIPE);
	wait_token_object_put(object);
	return true;
}

static bool test_wait_token_cancel_before_bind(void) {
	wait_token_object_t *object = NULL;
	TEST_CHECK(wait_token_object_create(&object) == 0);
	TEST_CHECK(wait_token_object_cancel(object) == 0);
	TEST_CHECK(wait_token_object_bind(object) == -ECANCELED);
	TEST_CHECK(wait_token_object_cancel(object) == -EALREADY);

	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	TEST_CHECK(wait_token_object_link_registration(object, &registration,
		generation, NULL, NULL, NULL, NULL) == -ECANCELED);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_NONE);
	TEST_CHECK(wait_registration_abort_prepare(&registration, generation));
	TEST_CHECK(wait_token_object_consume(object));
	TEST_CHECK(wait_token_object_close(object) == 0);
	return true;
}

static bool test_wait_token_operation_retry(void) {
	wait_token_object_t *object = NULL;
	TEST_CHECK(wait_token_object_create(&object) == 0);
	TEST_CHECK(wait_token_object_bind(object) == 0);
	wait_registration_t registration;
	wait_registration_init(&registration);

	uint64_t first;
	TEST_CHECK(wait_registration_prepare(&registration, &first) == 0);
	TEST_CHECK(wait_token_object_link_registration(object, &registration,
		first, NULL, NULL, NULL, NULL) == 0);
	TEST_CHECK(wait_registration_arm(&registration, first, &object->token));
	TEST_CHECK(wait_registration_win(&registration, first,
		WAIT_RESULT_CONDITION));
	TEST_CHECK(wait_token_state(&object->token) == WAIT_TOKEN_BOUND);
	TEST_CHECK(wait_registration_begin_cleanup(&registration, first));
	TEST_CHECK(wait_token_object_unlink_registration(object, &registration,
		first));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, first,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER)
		== (WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_complete_cleanup(&registration, first,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(&registration, first));

	uint64_t second;
	TEST_CHECK(wait_registration_prepare(&registration, &second) == 0);
	TEST_CHECK(wait_token_object_link_registration(object, &registration,
		second, NULL, NULL, NULL, NULL) == 0);
	TEST_CHECK(wait_registration_arm(&registration, second, &object->token));
	TEST_CHECK(wait_token_object_finish(object, WAIT_RESULT_CONDITION));
	TEST_CHECK(wait_registration_result(&registration, second)
		== WAIT_RESULT_CONDITION);
	TEST_CHECK(!wait_token_object_consume(object));
	TEST_CHECK(wait_registration_begin_cleanup(&registration, second));
	TEST_CHECK(wait_token_object_unlink_registration(object, &registration,
		second));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, second,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER)
		== (WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_complete_cleanup(&registration, second,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(&registration, second));
	TEST_CHECK(wait_token_object_consume(object));
	TEST_CHECK(wait_token_object_close(object) == 0);
	return true;
}

static bool test_wait_token_close_while_linked(void) {
	wait_token_object_t *object = NULL;
	TEST_CHECK(wait_token_object_create(&object) == 0);
	TEST_CHECK(wait_token_object_bind(object) == 0);
	wait_registration_t registration;
	wait_registration_init(&registration);
	uint64_t generation;
	TEST_CHECK(wait_registration_prepare(&registration, &generation) == 0);
	TEST_CHECK(wait_token_object_link_registration(object, &registration,
		generation, NULL, NULL, NULL, NULL) == 0);
	TEST_CHECK(wait_registration_arm(&registration, generation,
		&object->token));
	size_t released_before = wait_tokens_released;
	TEST_CHECK(wait_token_object_close(object) == 0);
	TEST_CHECK(wait_tokens_released == released_before);
	TEST_CHECK(wait_token_object_cancel(object) == -EPIPE);
	TEST_CHECK(wait_token_object_finish(object, WAIT_RESULT_TIMEOUT));
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_TIMEOUT);
	TEST_CHECK(wait_registration_begin_cleanup(&registration, generation));
	TEST_CHECK(wait_token_object_unlink_registration(object, &registration,
		generation));
	TEST_CHECK(wait_registration_claim_cleanup(&registration, generation,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER)
		== (WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_complete_cleanup(&registration, generation,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_tokens_released == released_before + 1);
	TEST_CHECK(wait_registration_consume(&registration, generation));
	return true;
}

bool wait_token_test(void) {
	const wait_token_test_backend_t backend = {
		.allocate = wait_token_host_allocate,
		.free = wait_token_host_free,
	};
	wait_token_set_test_backend(&backend);
	size_t allocated_before = wait_tokens_allocated;
	size_t released_before = wait_tokens_released;
	TEST_CHECK(test_wait_token_lifecycle());
	TEST_CHECK(test_wait_token_cancel_before_bind());
	TEST_CHECK(test_wait_token_operation_retry());
	TEST_CHECK(test_wait_token_close_while_linked());
	TEST_CHECK(wait_tokens_allocated - allocated_before == 4);
	TEST_CHECK(wait_tokens_released - released_before == 4);
	wait_token_set_test_backend(NULL);
	return true;
}
