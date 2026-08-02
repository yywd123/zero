#include <kernel/wait_token.h>

#include <mm/kmalloc.h>

#include <utils/atomic.h>
#include <utils/debug.h>
#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
static wait_token_test_backend_t test_backend;

void wait_token_set_test_backend(const wait_token_test_backend_t *backend) {
	test_backend = backend ? *backend : (wait_token_test_backend_t){0};
}
#endif

static wait_token_object_t *wait_token_object_allocate(void) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free)
		return test_backend.allocate(sizeof(wait_token_object_t));
#endif
	return kmalloc(sizeof(wait_token_object_t), 0);
}

static void wait_token_object_free(wait_token_object_t *object) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free) {
		test_backend.free(object);
		return;
	}
#endif
	kfree(object);
}

static void wait_token_object_release(kobject_t *base) {
	wait_token_object_t *object = container_of(base, wait_token_object_t,
		object);
	if(atomic_load(&object->token.link_claim, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&object->token.registration, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&object->token.link_readers, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&object->token.operation, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&object->token.operation_claim, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&object->token.operation_readers, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&object->token.operation_release_pending,
				ATOMIC_ACQUIRE) != 0
			|| object->bound_authority.attached
			|| atomic_load(&object->bound_authority.readers, ATOMIC_ACQUIRE) != 0)
		panic("wait token: release with active registration id=%lu",
			base->debug_id);
	wait_token_object_free(object);
}

void wait_token_object_put(wait_token_object_t *object) {
	if(!object) return;
	kobject_put(&object->object);
}

int wait_token_object_create(wait_token_object_t **out_object) {
	if(!out_object) return -EINVAL;
	*out_object = NULL;
	wait_token_object_t *object = wait_token_object_allocate();
	if(!object) return -ENOMEM;
	memset(object, 0, sizeof(*object));
	kobject_init(&object->object, KOBJECT_TYPE_WAIT_TOKEN,
		wait_token_object_release);
	wait_token_init(&object->token);
	capability_dependency_init(&object->bound_authority);
	*out_object = object;
	return 0;
}

int wait_token_object_bind(wait_token_object_t *object) {
	if(!object) return -EINVAL;
	if(!kobject_try_get_live(&object->object)) return -EPIPE;
	int ret = wait_token_bind(&object->token);
	wait_token_object_put(object);
	return ret;
}

int wait_token_object_link_registration(wait_token_object_t *object,
		wait_registration_t *registration, uint64_t generation,
		wait_token_wake_t wake, void *wake_context,
		wait_token_retain_t retain_context, wait_token_release_t release_context) {
	if(!object) return -EINVAL;
	if(!kobject_try_get_live(&object->object)) return -EPIPE;
	int ret = wait_token_link_registration(&object->token, registration,
		generation, wake, wake_context, retain_context, release_context);
	if(ret != 0) wait_token_object_put(object);
	return ret;
}

bool wait_token_object_unlink_registration(wait_token_object_t *object,
		wait_registration_t *registration, uint64_t generation) {
	if(!object || !kobject_try_get(&object->object)) return false;
	bool unlinked = wait_token_unlink_registration(&object->token,
		registration, generation);
	if(unlinked) wait_token_object_put(object);
	wait_token_object_put(object);
	return unlinked;
}

int wait_token_object_cancel(wait_token_object_t *object) {
	if(!object) return -EINVAL;
	if(!kobject_try_get_live(&object->object)) return -EPIPE;
	int ret = wait_token_cancel(&object->token);
	if(ret == 0 && object->bound_authority.table)
		capability_dependency_detach(&object->bound_authority);
	wait_token_object_put(object);
	return ret;
}

int wait_token_object_revoke(wait_token_object_t *object) {
	if(!object) return -EINVAL;
	return wait_token_revoke(&object->token);
}

bool wait_token_object_finish(wait_token_object_t *object,
		wait_result_t result) {
	if(!object || !kobject_try_get(&object->object)) return false;
	bool finished = wait_token_finish(&object->token, result);
	if(finished && object->bound_authority.table)
		capability_dependency_detach(&object->bound_authority);
	wait_token_object_put(object);
	return finished;
}

int wait_token_object_get_state(wait_token_object_t *object,
		wait_token_state_t *out_state) {
	if(!object || !out_state) return -EINVAL;
	if(!kobject_try_get_live(&object->object)) return -EPIPE;
	*out_state = wait_token_state(&object->token);
	wait_token_object_put(object);
	return 0;
}

bool wait_token_object_consume(wait_token_object_t *object) {
	if(!object || !kobject_try_get(&object->object)) return false;
	bool consumed = wait_token_consume(&object->token);
	wait_token_object_put(object);
	return consumed;
}

int wait_token_object_close(wait_token_object_t *object) {
	if(!object) return -EINVAL;
	int ret = kobject_begin_close(&object->object);
	if(ret != 0) return ret;
	wait_token_object_put(object);
	return 0;
}
