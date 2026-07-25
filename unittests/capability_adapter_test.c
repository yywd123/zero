#include <stdlib.h>
#include <string.h>

#include <kernel/wait_token_capability.h>

#include <mm/memory_slice_capability.h>

#include "test.h"

static void *adapter_allocate(size_t size) {
	return calloc(1, size);
}

static void adapter_free(void *allocation) {
	free(allocation);
}

static void adapter_lock(void) {
}

static void adapter_unlock(void) {
}

static int adapter_range_acquire(memory_object_t *parent, size_t offset,
		size_t length, uint32_t protections) {
	if(!parent || !kobject_try_get_live(&parent->object)) return -EPIPE;
	int ret = memory_object_range_validate_locked(parent, offset, length,
		protections);
	if(ret != 0) {
		kobject_put(&parent->object);
		return ret;
	}
	parent->active_operations++;
	return 0;
}

static void adapter_range_release(memory_object_t *parent) {
	parent->active_operations--;
	kobject_put(&parent->object);
}

static irq_flags_t adapter_parent_lock(memory_object_t *parent) {
	(void)parent;
	return 0;
}

static void adapter_parent_unlock(memory_object_t *parent,
		irq_flags_t flags) {
	(void)parent;
	(void)flags;
}

static void adapter_parent_release(kobject_t *base) {
	(void)base;
}

static void adapter_parent_init(memory_object_t *parent, uint8_t *seals) {
	memset(parent, 0, sizeof(*parent));
	kobject_init(&parent->object, KOBJECT_TYPE_MEMORY_OBJECT,
		adapter_parent_release);
	list_init(&parent->mappings);
	parent->size = 2 * MEM_4K;
	parent->nr_pages = 2;
	parent->page_seals = seals;
	parent->committed = true;
}

static bool memory_slice_capability_adapter_test(process_t *process) {
	uint8_t seals[2] = {0};
	memory_object_t parent;
	adapter_parent_init(&parent, seals);
	cap_handle_t parent_handle = CAP_HANDLE_INVALID;
	uint64_t parent_rights = CAP_RIGHT_MEMORY_CREATE_SLICE
		| CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_CLOSE;
	TEST_CHECK(capability_install(&process->capabilities, &parent.object,
		parent_rights, CAP_ENTRY_DELEGATABLE, &parent_handle) == 0);

	syscall_memory_slice_create_descriptor_t descriptor = {
		.size = SYSCALL_MEMORY_SLICE_CREATE_DESCRIPTOR_V1_SIZE,
		.version = SYSCALL_ABI_VERSION,
		.parent_memory = parent_handle,
		.length = MEM_4K,
		.maximum_protections = MEMORY_PROT_READ | MEMORY_PROT_WRITE,
		.capability_flags = CAP_ENTRY_DELEGATABLE,
		.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT
			| CAP_RIGHT_CLOSE,
	};
	cap_handle_t slice_handle = cap_handle_make(7, 7);
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == 0);
	TEST_CHECK(slice_handle != CAP_HANDLE_INVALID);

	kobject_t *base = NULL;
	TEST_CHECK(capability_lookup(&process->capabilities, slice_handle,
		KOBJECT_TYPE_MEMORY_SLICE, CAP_RIGHT_MEMORY_MAP, &base) == 0);
	memory_slice_t *slice = container_of(base, memory_slice_t, object);
	TEST_CHECK(slice->parent == &parent);
	TEST_CHECK(slice->offset == 0 && slice->length == MEM_4K);
	TEST_CHECK(slice->maximum_protections
		== (MEMORY_PROT_READ | MEMORY_PROT_WRITE));
	kobject_put(base);

	descriptor.capability_flags = CAP_ENTRY_TRANSFERABLE;
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -EPERM);
	TEST_CHECK(slice_handle == CAP_HANDLE_INVALID);
	descriptor.capability_flags = CAP_ENTRY_DELEGATABLE;

	descriptor.flags = 1;
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -EINVAL);
	TEST_CHECK(slice_handle == CAP_HANDLE_INVALID);
	descriptor.flags = 0;
	descriptor.version++;
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -EPROTONOSUPPORT);
	descriptor.version = SYSCALL_ABI_VERSION;
	descriptor.size = SYSCALL_DESCRIPTOR_MAX_SIZE + 1;
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -E2BIG);
	descriptor.size = SYSCALL_MEMORY_SLICE_CREATE_DESCRIPTOR_V1_SIZE;
	descriptor.rights = CAP_RIGHT_MEMORY_SEAL;
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -EINVAL);
	descriptor.rights = CAP_RIGHT_MEMORY_MAP;
	descriptor.capability_flags = CAP_ENTRY_FLAGS_MASK | BIT(8);
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -EINVAL);
	descriptor.capability_flags = 0;

	memory_object_t weak_parent;
	adapter_parent_init(&weak_parent, seals);
	cap_handle_t weak_handle = CAP_HANDLE_INVALID;
	TEST_CHECK(capability_install(&process->capabilities, &weak_parent.object,
		CAP_RIGHT_MEMORY_MAP, 0, &weak_handle) == 0);
	descriptor.parent_memory = weak_handle;
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -EPERM);

	memory_object_t create_only_parent;
	adapter_parent_init(&create_only_parent, seals);
	cap_handle_t create_only_handle = CAP_HANDLE_INVALID;
	TEST_CHECK(capability_install(&process->capabilities,
		&create_only_parent.object, CAP_RIGHT_MEMORY_CREATE_SLICE, 0,
		&create_only_handle) == 0);
	descriptor.parent_memory = create_only_handle;
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -EPERM);

	kobject_put(&create_only_parent.object);
	kobject_put(&weak_parent.object);
	kobject_put(&parent.object);
	capability_table_destroy(&process->capabilities);
	return true;
}

static bool wait_token_capability_adapter_test(process_t *process) {
	syscall_wait_token_create_descriptor_t descriptor = {
		.size = SYSCALL_WAIT_TOKEN_CREATE_DESCRIPTOR_V1_SIZE,
		.version = SYSCALL_ABI_VERSION,
		.rights = CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL
			| CAP_RIGHT_CLOSE,
		.capability_flags = CAP_ENTRY_REVOCABLE,
	};
	cap_handle_t handle = CAP_HANDLE_INVALID;
	TEST_CHECK(wait_token_capability_create_descriptor(process, &descriptor,
		&handle) == 0);
	TEST_CHECK(handle != CAP_HANDLE_INVALID);

	wait_token_object_t *token = NULL;
	TEST_CHECK(wait_token_capability_bind(process, handle, &token) == 0);
	TEST_CHECK(token != NULL);
	TEST_CHECK(wait_token_state(&token->token) == WAIT_TOKEN_BOUND);
	TEST_CHECK(wait_token_capability_cancel(process, handle) == 0);
	TEST_CHECK(wait_token_state(&token->token) == WAIT_TOKEN_CANCELED);
	wait_token_object_put(token);

	descriptor.reserved1 = 1;
	TEST_CHECK(wait_token_capability_create_descriptor(process, &descriptor,
		&handle) == -EINVAL);
	TEST_CHECK(handle == CAP_HANDLE_INVALID);
	descriptor.reserved1 = 0;
	descriptor.rights = CAP_RIGHT_MEMORY_MAP;
	TEST_CHECK(wait_token_capability_create_descriptor(process, &descriptor,
		&handle) == -EINVAL);
	descriptor.rights = CAP_RIGHT_WAIT_BIND;
	descriptor.capability_flags = BIT(10);
	TEST_CHECK(wait_token_capability_create_descriptor(process, &descriptor,
		&handle) == -EINVAL);
	descriptor.capability_flags = 0;

	cap_handle_t bind_only = CAP_HANDLE_INVALID;
	TEST_CHECK(wait_token_capability_create_descriptor(process, &descriptor,
		&bind_only) == 0);
	TEST_CHECK(wait_token_capability_cancel(process, bind_only) == -EPERM);

	descriptor.rights = CAP_RIGHT_WAIT_CANCEL;
	cap_handle_t cancel_only = CAP_HANDLE_INVALID;
	TEST_CHECK(wait_token_capability_create_descriptor(process, &descriptor,
		&cancel_only) == 0);
	token = NULL;
	TEST_CHECK(wait_token_capability_bind(process, cancel_only, &token) == -EPERM);
	TEST_CHECK(token == NULL);
	TEST_CHECK(wait_token_capability_bind(process, cancel_only, NULL) == -EINVAL);
	TEST_CHECK(wait_token_capability_cancel(process, cancel_only) == 0);
	TEST_CHECK(wait_token_capability_cancel(process, cancel_only) == -EALREADY);
	return true;
}

bool capability_adapter_test(void) {
	const capability_test_backend_t capability_backend = {
		.allocate = adapter_allocate,
		.free = adapter_free,
		.lock = adapter_lock,
		.unlock = adapter_unlock,
	};
	const memory_slice_test_backend_t slice_backend = {
		.allocate = adapter_allocate,
		.free = adapter_free,
		.range_acquire = adapter_range_acquire,
		.range_release = adapter_range_release,
		.parent_lock_acquire = adapter_parent_lock,
		.parent_lock_release = adapter_parent_unlock,
	};
	const wait_token_test_backend_t token_backend = {
		.allocate = adapter_allocate,
		.free = adapter_free,
	};
	capability_set_test_backend(&capability_backend);
	memory_slice_set_test_backend(&slice_backend);
	wait_token_set_test_backend(&token_backend);

	process_t process;
	memset(&process, 0, sizeof(process));
	capability_table_init(&process.capabilities, 32);
	TEST_CHECK(memory_slice_capability_adapter_test(&process));
	capability_table_init(&process.capabilities, 32);
	TEST_CHECK(wait_token_capability_adapter_test(&process));
	capability_table_destroy(&process.capabilities);

	wait_token_set_test_backend(NULL);
	memory_slice_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	return true;
}
