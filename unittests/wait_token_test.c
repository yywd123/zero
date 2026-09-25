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
	TEST_CHECK(wait_token_object_cancel(object) == -EOBJCLOSED);
	TEST_CHECK(wait_token_object_bind(object) == -EOBJCLOSED);
	TEST_CHECK(wait_token_object_close(object) == -EOBJCLOSED);
	wait_token_object_put(object);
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
	TEST_CHECK(wait_tokens_allocated - allocated_before == 1);
	TEST_CHECK(wait_tokens_released - released_before == 1);
	wait_token_set_test_backend(NULL);
	return true;
}
