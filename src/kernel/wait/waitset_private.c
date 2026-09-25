#include <kernel/waitset_private.h>

#include <kernel/sched.h>

#include <mm/kmalloc.h>
#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

typedef enum waitset_private_source_kind {
	WAITSET_PRIVATE_ENDPOINT,
	WAITSET_PRIVATE_PROCESS,
} waitset_private_source_kind_t;

typedef struct waitset_private_registration {
	waitset_core_registration_t core;
	struct waitset_private *owner;
	capability_dependency_t dependency;
	capability_authority_ref_t authority;
	volatile int32_t terminal_error;
	waitset_private_source_kind_t kind;
	union {
		struct {
			endpoint_t *endpoint;
			endpoint_wait_kind_t kind;
			endpoint_send_shape_t shape;
			endpoint_waiter_t waiter;
		} endpoint;
		struct {
			process_t *process;
			process_waiter_t waiter;
		} process;
	};
} waitset_private_registration_t;

struct waitset_private {
	kobject_t object;
	resource_account_t *account;
	waitset_core_t core;
	uint32_t capacity;
	waitset_core_registration_t *slots[];
};

static void waitset_private_release(kobject_t *object);

#ifdef ZERO_HOST_TEST
static waitset_private_test_backend_t test_backend;

void waitset_private_set_test_backend(
		const waitset_private_test_backend_t *backend) {
	test_backend = backend ? *backend : (waitset_private_test_backend_t){0};
}
#endif

static void *waitset_allocate(size_t size) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free)
		return test_backend.allocate(size);
#endif
	return kmalloc(size, 0);
}

static void waitset_free(void *allocation) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free) {
		test_backend.free(allocation);
		return;
	}
#endif
	kfree(allocation);
}

static waitset_private_registration_t *private_registration(
		waitset_core_source_wait_t *source_wait) {
	return container_of(source_wait->registration,
		waitset_private_registration_t, core);
}

static int registration_terminal_error(
		waitset_private_registration_t *registration) {
	return atomic_load(&registration->terminal_error, ATOMIC_ACQUIRE);
}

static void registration_dependency_wake(void *context, int error) {
	waitset_private_registration_t *registration = context;
	atomic_store(&registration->terminal_error,
		error ? error : -EKEYREVOKED, ATOMIC_RELEASE);
	wait_operation_t *operation = waitset_core_active_operation_get(
		&registration->owner->core);
	if(!operation) return;
	if(wait_operation_complete(operation, WAIT_RESULT_REVOKED,
		registration_terminal_error(registration)))
		(void)sched_wait_operation_wake(operation);
	wait_operation_put(operation);
}

static void endpoint_source_detach(
		wait_operation_participant_t *participant) {
	waitset_core_source_wait_t *source_wait = container_of(participant,
		waitset_core_source_wait_t, participant);
	waitset_private_registration_t *registration
		= private_registration(source_wait);
	if(endpoint_waiter_try_detach_operation(&registration->endpoint.waiter))
		(void)wait_operation_participant_settle(participant);
}

static int endpoint_source_attach_and_arm(void *opaque,
		wait_operation_t *operation,
		waitset_core_source_wait_t *source_wait) {
	waitset_private_registration_t *registration = opaque;
	int terminal_error = registration_terminal_error(registration);
	if(terminal_error != 0) return terminal_error;
	return endpoint_waiter_attach_operation(registration->endpoint.endpoint,
		&registration->endpoint.waiter, registration->endpoint.kind,
		registration->endpoint.kind == ENDPOINT_WAIT_SEND
			? &registration->endpoint.shape : NULL,
		operation, &source_wait->participant, endpoint_source_detach, true);
}

static bool endpoint_source_try_detach(void *opaque,
		waitset_core_source_wait_t *source_wait) {
	(void)source_wait;
	waitset_private_registration_t *registration = opaque;
	return endpoint_waiter_try_detach_operation(&registration->endpoint.waiter);
}

static bool endpoint_source_is_ready(void *opaque) {
	waitset_private_registration_t *registration = opaque;
	if(registration_terminal_error(registration) != 0) return false;
	return endpoint_wait_is_ready(registration->endpoint.endpoint,
		registration->endpoint.kind,
		registration->endpoint.kind == ENDPOINT_WAIT_SEND
			? &registration->endpoint.shape : NULL, true);
}

static const waitset_core_source_ops_t endpoint_source_ops = {
	.attach_and_arm = endpoint_source_attach_and_arm,
	.try_detach = endpoint_source_try_detach,
	.is_ready = endpoint_source_is_ready,
};

static void process_source_detach(
		wait_operation_participant_t *participant) {
	waitset_core_source_wait_t *source_wait = container_of(participant,
		waitset_core_source_wait_t, participant);
	waitset_private_registration_t *registration
		= private_registration(source_wait);
	if(process_waiter_try_detach_operation(&registration->process.waiter))
		(void)wait_operation_participant_settle(participant);
}

static int process_source_attach_and_arm(void *opaque,
		wait_operation_t *operation,
		waitset_core_source_wait_t *source_wait) {
	waitset_private_registration_t *registration = opaque;
	int terminal_error = registration_terminal_error(registration);
	if(terminal_error != 0) return terminal_error;
	return process_waiter_attach_operation(registration->process.process,
		&registration->process.waiter, operation, &source_wait->participant,
		process_source_detach);
}

static bool process_source_try_detach(void *opaque,
		waitset_core_source_wait_t *source_wait) {
	(void)source_wait;
	waitset_private_registration_t *registration = opaque;
	return process_waiter_try_detach_operation(&registration->process.waiter);
}

static bool process_source_is_ready(void *opaque) {
	waitset_private_registration_t *registration = opaque;
	if(registration_terminal_error(registration) != 0) return false;
	return process_wait_is_exited(registration->process.process);
}

static const waitset_core_source_ops_t process_source_ops = {
	.attach_and_arm = process_source_attach_and_arm,
	.try_detach = process_source_try_detach,
	.is_ready = process_source_is_ready,
};

int waitset_private_create(resource_account_t *account, uint32_t capacity,
		waitset_private_t **out_waitset) {
	if(out_waitset) *out_waitset = NULL;
	if(!account || !out_waitset || capacity == 0) return -EINVAL;
	size_t slot_bytes;
	size_t allocation_size;
	if(__builtin_mul_overflow((size_t)capacity,
			sizeof(waitset_core_registration_t *), &slot_bytes)
			|| __builtin_add_overflow(sizeof(waitset_private_t), slot_bytes,
				&allocation_size))
		return -EOVERFLOW;
	if(!resource_account_try_get(account)) return -EOBJCLOSED;
	waitset_private_t *waitset = waitset_allocate(allocation_size);
	if(!waitset) {
		resource_account_release(account);
		return -ENOMEM;
	}
	memset(waitset, 0, allocation_size);
	kobject_init(&waitset->object, KOBJECT_TYPE_WAITSET, waitset_private_release);
	waitset->account = account;
	waitset->capacity = capacity;
	int ret = waitset_core_init(&waitset->core, waitset->slots, capacity);
	if(ret != 0) {
		waitset_free(waitset);
		resource_account_release(account);
		return ret;
	}
	*out_waitset = waitset;
	return 0;
}

bool waitset_private_try_get(waitset_private_t *waitset) {
	return waitset && kobject_try_get(&waitset->object);
}

static void registration_release(waitset_private_t *waitset,
		waitset_private_registration_t *registration) {
	if(registration->authority.object) {
		capability_dependency_detach(&registration->dependency);
		capability_authority_ref_release(&registration->authority);
	}
	if(registration->kind == WAITSET_PRIVATE_ENDPOINT)
		endpoint_put(registration->endpoint.endpoint);
	else
		kobject_put(&registration->process.process->object);
	if(resource_account_debit(waitset->account, RESOURCE_WAITERS, 1) != 0)
		panic("waitset private: registration charge mismatch");
	waitset_free(registration);
}

static void waitset_private_release(kobject_t *object) {
	waitset_private_t *waitset = container_of(object, waitset_private_t, object);
	if(waitset->core.active) panic("waitset private: release while active");
	for(uint32_t i = 0; i < waitset->capacity; i++) {
		waitset_core_registration_t *core_registration = waitset->slots[i];
		if(!core_registration) continue;
		waitset->slots[i] = NULL;
		registration_release(waitset, container_of(core_registration,
			waitset_private_registration_t, core));
	}
	resource_account_release(waitset->account);
	waitset_free(waitset);
}

void waitset_private_put(waitset_private_t *waitset) {
	if(waitset) kobject_put(&waitset->object);
}

kobject_t *waitset_private_kobject(waitset_private_t *waitset) {
	return waitset ? &waitset->object : NULL;
}

waitset_private_t *waitset_private_from_kobject(kobject_t *object) {
	return object && object->type == KOBJECT_TYPE_WAITSET
		? container_of(object, waitset_private_t, object) : NULL;
}

static int registration_publish(waitset_private_t *waitset,
		waitset_private_registration_t *registration) {
	int ret = resource_account_charge(waitset->account, RESOURCE_WAITERS, 1);
	if(ret != 0) return ret;
	ret = waitset_core_add(&waitset->core, &registration->core);
	if(ret != 0)
		resource_account_debit(waitset->account, RESOURCE_WAITERS, 1);
	return ret;
}

static int registration_authorize(waitset_private_registration_t *registration,
		capability_table_t *table, cap_handle_t handle,
		const capability_authority_ref_t *authority) {
	capability_dependency_init(&registration->dependency);
	if(!table && !authority) return 0;
	if(!table || !authority || !authority->object) return -EINVAL;
	if(!kobject_try_get(authority->object)) return -EOBJCLOSED;
	registration->authority = *authority;
	int ret = capability_dependency_attach_mode(table, handle,
		&registration->authority, CAPABILITY_DEPENDENCY_REVOKE_ONLY,
		registration_dependency_wake, registration, &registration->dependency);
	if(ret != 0) capability_authority_ref_release(&registration->authority);
	return ret;
}

int waitset_private_add_endpoint(waitset_private_t *waitset, uint64_t id,
		endpoint_t *endpoint, endpoint_wait_kind_t kind,
		const endpoint_send_shape_t *shape) {
	return waitset_private_add_endpoint_authorized(waitset, id, endpoint, kind,
		shape, NULL, CAP_HANDLE_INVALID, NULL);
}

int waitset_private_add_endpoint_authorized(waitset_private_t *waitset,
		uint64_t id, endpoint_t *endpoint, endpoint_wait_kind_t kind,
		const endpoint_send_shape_t *shape, capability_table_t *table,
		cap_handle_t handle, const capability_authority_ref_t *authority) {
	if(!waitset || !endpoint || id == 0 || (kind != ENDPOINT_WAIT_SEND
			&& kind != ENDPOINT_WAIT_RECEIVE)
			|| (kind == ENDPOINT_WAIT_SEND && !shape))
		return -EINVAL;
	if(!endpoint_try_get(endpoint)) return -EOBJCLOSED;
	if(kind == ENDPOINT_WAIT_SEND) {
		int ret = endpoint_send_shape_validate(endpoint, shape);
		if(ret != 0) {
			endpoint_put(endpoint);
			return ret;
		}
	}
	waitset_private_registration_t *registration
		= waitset_allocate(sizeof(*registration));
	if(!registration) {
		endpoint_put(endpoint);
		return -ENOMEM;
	}
	memset(registration, 0, sizeof(*registration));
	registration->owner = waitset;
	registration->kind = WAITSET_PRIVATE_ENDPOINT;
	registration->core = (waitset_core_registration_t) {
		.id = id,
		.ops = &endpoint_source_ops,
		.source = registration,
	};
	registration->endpoint.endpoint = endpoint;
	registration->endpoint.kind = kind;
	if(shape) registration->endpoint.shape = *shape;
	endpoint_waiter_init(&registration->endpoint.waiter);
	int ret = registration_authorize(registration, table, handle, authority);
	if(ret == 0) ret = registration_publish(waitset, registration);
	if(ret != 0) {
		if(registration->authority.object) {
			capability_dependency_detach(&registration->dependency);
			capability_authority_ref_release(&registration->authority);
		}
		endpoint_put(endpoint);
		waitset_free(registration);
	}
	return ret;
}

int waitset_private_add_process(waitset_private_t *waitset, uint64_t id,
		process_t *process) {
	return waitset_private_add_process_authorized(waitset, id, process, NULL,
		CAP_HANDLE_INVALID, NULL);
}

int waitset_private_add_process_authorized(waitset_private_t *waitset,
		uint64_t id, process_t *process, capability_table_t *table,
		cap_handle_t handle, const capability_authority_ref_t *authority) {
	if(!waitset || !process || id == 0) return -EINVAL;
	if(!kobject_try_get(&process->object)) return -EOBJCLOSED;
	waitset_private_registration_t *registration
		= waitset_allocate(sizeof(*registration));
	if(!registration) {
		kobject_put(&process->object);
		return -ENOMEM;
	}
	memset(registration, 0, sizeof(*registration));
	registration->owner = waitset;
	registration->kind = WAITSET_PRIVATE_PROCESS;
	registration->core = (waitset_core_registration_t) {
		.id = id,
		.ops = &process_source_ops,
		.source = registration,
	};
	registration->process.process = process;
	process_waiter_init(&registration->process.waiter);
	int ret = registration_authorize(registration, table, handle, authority);
	if(ret == 0) ret = registration_publish(waitset, registration);
	if(ret != 0) {
		if(registration->authority.object) {
			capability_dependency_detach(&registration->dependency);
			capability_authority_ref_release(&registration->authority);
		}
		kobject_put(&process->object);
		waitset_free(registration);
	}
	return ret;
}

int waitset_private_remove(waitset_private_t *waitset, uint64_t id) {
	if(!waitset) return -EINVAL;
	waitset_core_registration_t *core_registration = NULL;
	int ret = waitset_core_remove(&waitset->core, id, &core_registration);
	if(ret == 0) registration_release(waitset, container_of(core_registration,
		waitset_private_registration_t, core));
	return ret;
}

static void active_owner_release(void *owner) {
	waitset_private_put(owner);
}

int waitset_private_wait_begin(waitset_private_t *waitset,
		waitset_core_wait_t **out_wait) {
	int ret = waitset_private_wait_prepare(waitset, out_wait);
	if(ret != 0) return ret;
	return waitset_private_wait_arm(*out_wait);
}

int waitset_private_wait_prepare(waitset_private_t *waitset,
		waitset_core_wait_t **out_wait) {
	if(!waitset || !out_wait) return -EINVAL;
	if(!waitset_private_try_get(waitset)) return -EOBJCLOSED;
	int ret = waitset_core_wait_prepare_owned(&waitset->core, waitset->account,
		waitset, active_owner_release, out_wait);
	if(ret != 0) waitset_private_put(waitset);
	return ret;
}

int waitset_private_wait_arm(waitset_core_wait_t *wait) {
	return waitset_core_wait_arm(wait);
}

int waitset_private_wait_scan(waitset_core_wait_t *wait,
		waitset_core_record_t *records, uint32_t capacity,
		waitset_core_scan_t *out_scan) {
	return waitset_core_wait_scan(wait, records, capacity, out_scan);
}

int waitset_private_wait_end(waitset_core_wait_t *wait,
		const waitset_core_scan_t *committed_scan) {
	return waitset_core_wait_end(wait, committed_scan);
}

int waitset_private_wait_end_retained(waitset_core_wait_t *wait,
		const waitset_core_scan_t *committed_scan) {
	return waitset_core_wait_end_retained(wait, committed_scan);
}
