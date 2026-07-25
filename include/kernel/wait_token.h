#pragma once

#include <kernel/capability.h>
#include <kernel/kobject.h>
#include <kernel/wait.h>

typedef struct wait_token_object {
	kobject_t object;
	wait_token_t token;
	capability_dependency_t bound_authority;
} wait_token_object_t;

/* Returns the creator reference. */
int wait_token_object_create(wait_token_object_t **out_object);

int wait_token_object_bind(wait_token_object_t *object);
int wait_token_object_link_registration(wait_token_object_t *object,
	wait_registration_t *registration, uint64_t generation,
	wait_token_wake_t wake, void *wake_context,
	wait_token_retain_t retain_context, wait_token_release_t release_context);
bool wait_token_object_unlink_registration(wait_token_object_t *object,
	wait_registration_t *registration, uint64_t generation);
int wait_token_object_cancel(wait_token_object_t *object);
int wait_token_object_revoke(wait_token_object_t *object);
/* Settlement operations remain valid for an operation that began before close. */
bool wait_token_object_finish(wait_token_object_t *object,
	wait_result_t result);
int wait_token_object_get_state(wait_token_object_t *object,
	wait_token_state_t *out_state);
bool wait_token_object_consume(wait_token_object_t *object);

void wait_token_object_put(wait_token_object_t *object);
/* Publishes closing and consumes the creator reference. It does not cancel. */
int wait_token_object_close(wait_token_object_t *object);

#ifdef ZERO_HOST_TEST
typedef struct wait_token_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
} wait_token_test_backend_t;
void wait_token_set_test_backend(const wait_token_test_backend_t *backend);
#endif
