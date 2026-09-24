#include <stdlib.h>
#include <string.h>

#include <kernel/wait_token_capability.h>
#include <kernel/resource_account.h>

#include <kernel/memory_slice_capability.h>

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

static size_t adapter_tokens_allocated;
static size_t adapter_tokens_released;

typedef struct adapter_account {
	resource_account_t account;
	bool released;
} adapter_account_t;

static void adapter_account_release(resource_account_t *account) {
	container_of(account, adapter_account_t, account)->released = true;
}

static void *adapter_token_allocate(size_t size) {
	void *allocation = calloc(1, size);
	if(allocation) adapter_tokens_allocated++;
	return allocation;
}

static void adapter_token_free(void *allocation) {
	adapter_tokens_released++;
	free(allocation);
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

static bool adapter_capability_accounting_test(void) {
	uint64_t quotas[] = {2};
	adapter_account_t owner = {0};
	TEST_CHECK(resource_account_init(&owner.account, quotas, 1,
		adapter_account_release) == 0);
	capability_table_t table;
	capability_table_init(&table, 4);
	capability_table_bind_resource_account(&table, &owner.account, 0);
	memory_object_t object = {0};
	uint8_t seals[2] = {0};
	adapter_parent_init(&object, seals);
	cap_handle_t first;
	cap_handle_t second;
	cap_handle_t third;
	TEST_CHECK(capability_install(&table, &object.object, CAP_RIGHT_CLOSE, 0,
		&first) == 0);
	TEST_CHECK(capability_install(&table, &object.object, CAP_RIGHT_CLOSE, 0,
		&second) == 0);
	TEST_CHECK(capability_install(&table, &object.object, CAP_RIGHT_CLOSE, 0,
		&third) == -EDQUOT);
	uint64_t usage;
	TEST_CHECK(resource_account_read(&owner.account, 0, &usage, NULL) == 0
		&& usage == 2);
	TEST_CHECK(capability_close(&table, first) == 0);
	TEST_CHECK(capability_close(&table, second) == 0);
	TEST_CHECK(resource_account_read(&owner.account, 0, &usage, NULL) == 0
		&& usage == 0);
	capability_table_destroy(&table);
	kobject_put(&object.object);
	resource_account_release(&owner.account);
	TEST_CHECK(owner.released);
	return true;
}

static bool adapter_capability_transfer_accounting_test(void) {
	const uint64_t one[] = {1};
	const uint64_t zero[] = {0};
	adapter_account_t root = {0};
	adapter_account_t left = {0};
	adapter_account_t right = {0};
	adapter_account_t full_target = {0};
	TEST_CHECK(resource_account_init(&root.account, one, 1,
		adapter_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&left.account, &root.account, one, 1,
		adapter_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&right.account, &root.account, one, 1,
		adapter_account_release) == 0);
	TEST_CHECK(resource_account_init(&full_target.account, zero, 1,
		adapter_account_release) == 0);

	capability_table_t source;
	capability_table_t same;
	capability_table_t sibling;
	capability_table_t blocked;
	capability_table_init(&source, 4);
	capability_table_init(&same, 4);
	capability_table_init(&sibling, 4);
	capability_table_init(&blocked, 4);
	capability_table_bind_resource_account(&source, &left.account, 0);
	capability_table_bind_resource_account(&same, &left.account, 0);
	capability_table_bind_resource_account(&sibling, &right.account, 0);
	capability_table_bind_resource_account(&blocked, &full_target.account, 0);
	memory_object_t object = {0};
	uint8_t seals[2] = {0};
	adapter_parent_init(&object, seals);
	const uint64_t rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_TRANSFER
		| CAP_RIGHT_CLOSE;
	cap_handle_t handle;
	cap_handle_t moved;
	TEST_CHECK(capability_install(&source, &object.object, rights,
		CAP_ENTRY_TRANSFERABLE, &handle) == 0);
	TEST_CHECK(capability_move(&source, handle, &same, rights,
		CAP_ENTRY_TRANSFERABLE, &moved) == 0);
	TEST_CHECK(capability_move(&same, moved, &sibling, rights,
		CAP_ENTRY_TRANSFERABLE, &handle) == 0);
	TEST_CHECK(capability_move(&sibling, handle, &blocked, rights,
		CAP_ENTRY_TRANSFERABLE, &moved) == -EDQUOT);
	kobject_t *lookup = NULL;
	TEST_CHECK(capability_lookup(&sibling, handle, KOBJECT_TYPE_MEMORY_OBJECT,
		CAP_RIGHT_MEMORY_MAP, &lookup) == 0);
	kobject_put(lookup);
	uint64_t usage;
	TEST_CHECK(resource_account_read(&root.account, 0, &usage, NULL) == 0
		&& usage == 1);
	TEST_CHECK(resource_account_read(&right.account, 0, &usage, NULL) == 0
		&& usage == 1);
	TEST_CHECK(resource_account_read(&full_target.account, 0, &usage, NULL) == 0
		&& usage == 0);

	capability_table_destroy(&source);
	capability_table_destroy(&same);
	capability_table_destroy(&sibling);
	capability_table_destroy(&blocked);
	kobject_put(&object.object);
	resource_account_release(&left.account);
	resource_account_release(&right.account);
	resource_account_release(&root.account);
	resource_account_release(&full_target.account);
	TEST_CHECK(root.released && left.released && right.released
		&& full_target.released);
	return true;
}

static bool memory_slice_capability_adapter_test(process_t *process) {
	uint8_t seals[2] = {0};
	memory_object_t parent;
	adapter_parent_init(&parent, seals);
	cap_handle_t parent_handle = CAP_HANDLE_INVALID;
	uint64_t parent_rights
		= ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE
		| CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_CLOSE;
	TEST_CHECK(capability_install(&process->capabilities, &parent.object,
		parent_rights, CAP_ENTRY_DELEGATABLE, &parent_handle) == 0);

	zero_experimental_memory_slice_create_descriptor_t descriptor = {
		.size = ZERO_EXPERIMENTAL_MEMORY_SLICE_CREATE_DESCRIPTOR_SIZE,
		.version = ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH,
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
	descriptor.version = ZERO_EXPERIMENTAL_MEMORY_SLICE_ABI_EPOCH;
	descriptor.size = SYSCALL_DESCRIPTOR_MAX_SIZE + 1;
	TEST_CHECK(memory_slice_capability_create_descriptor(process, &descriptor,
		&slice_handle) == -E2BIG);
	descriptor.size = ZERO_EXPERIMENTAL_MEMORY_SLICE_CREATE_DESCRIPTOR_SIZE;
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
		&create_only_parent.object,
		ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE, 0,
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
	zero_experimental_wait_token_create_descriptor_t descriptor = {
		.size = ZERO_EXPERIMENTAL_WAIT_TOKEN_CREATE_DESCRIPTOR_SIZE,
		.version = ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH,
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

static bool wait_token_registration_start(wait_token_object_t *token,
		wait_registration_t *registration, uint64_t *generation) {
	wait_registration_init(registration);
	TEST_CHECK(wait_registration_prepare(registration, generation) == 0);
	TEST_CHECK(wait_token_object_link_registration(token, registration,
		*generation, NULL, NULL, NULL, NULL) == 0);
	TEST_CHECK(wait_registration_arm(registration, *generation, &token->token));
	return true;
}

static bool wait_token_registration_finish(wait_token_object_t *token,
		wait_registration_t *registration, uint64_t generation) {
	TEST_CHECK(wait_registration_begin_cleanup(registration, generation));
	TEST_CHECK(wait_token_object_unlink_registration(token, registration,
		generation));
	TEST_CHECK(wait_registration_claim_cleanup(registration, generation,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER)
		== (WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_complete_cleanup(registration, generation,
		WAIT_CLEANUP_TOKEN | WAIT_CLEANUP_SCHEDULER));
	TEST_CHECK(wait_registration_consume(registration, generation));
	TEST_CHECK(wait_token_object_consume(token));
	wait_token_object_put(token);
	return true;
}

static bool wait_token_lineage_revoke_test(void) {
	const uint64_t rights = CAP_RIGHT_WAIT_TOKEN_ALL;
	const uint32_t flags = CAP_ENTRY_TRANSFERABLE | CAP_ENTRY_DELEGATABLE
		| CAP_ENTRY_REVOCABLE;
	size_t allocated_before = adapter_tokens_allocated;
	size_t released_before = adapter_tokens_released;

	/* The bound node and its ancestors revoke the wait, but a sibling does not. */
	process_t process = {0};
	capability_table_init(&process.capabilities, 8);
	wait_token_object_t *created = NULL;
	TEST_CHECK(wait_token_object_create(&created) == 0);
	cap_handle_t root;
	TEST_CHECK(capability_install(&process.capabilities, &created->object,
		rights, flags,
		&root) == 0);
	wait_token_object_put(created);
	cap_handle_t bound;
	cap_handle_t sibling;
	TEST_CHECK(capability_duplicate(&process.capabilities, root, rights, flags,
		&bound) == 0);
	TEST_CHECK(capability_duplicate(&process.capabilities, root, rights, flags,
		&sibling) == 0);
	wait_token_object_t *token = NULL;
	TEST_CHECK(wait_token_capability_bind(&process, bound, &token) == 0);
	wait_registration_t registration;
	uint64_t generation;
	TEST_CHECK(wait_token_registration_start(token, &registration, &generation));
	TEST_CHECK(capability_revoke(&process.capabilities, sibling) == 0);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_NONE);
	TEST_CHECK(capability_revoke(&process.capabilities, root) == 0);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_REVOKED);
	TEST_CHECK(wait_token_state(&token->token) == WAIT_TOKEN_REVOKED);
	TEST_CHECK(wait_token_registration_finish(token, &registration, generation));
	capability_table_destroy(&process.capabilities);

	/* Revoking the exact node bound by the wait also terminates it. */
	capability_table_init(&process.capabilities, 4);
	cap_handle_t revoke_handle;
	TEST_CHECK(wait_token_capability_create(&process, rights, flags,
		&revoke_handle) == 0);
	TEST_CHECK(wait_token_capability_bind(&process, revoke_handle, &token) == 0);
	TEST_CHECK(wait_token_registration_start(token, &registration, &generation));
	TEST_CHECK(capability_revoke(&process.capabilities, revoke_handle) == 0);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_REVOKED);
	TEST_CHECK(wait_token_registration_finish(token, &registration, generation));
	capability_table_destroy(&process.capabilities);

	/* Closing the bound slot is not revocation; another winner still settles it. */
	capability_table_init(&process.capabilities, 4);
	cap_handle_t close_handle;
	TEST_CHECK(wait_token_capability_create(&process, rights, flags,
		&close_handle) == 0);
	TEST_CHECK(wait_token_capability_bind(&process, close_handle, &token) == 0);
	TEST_CHECK(wait_token_registration_start(token, &registration, &generation));
	TEST_CHECK(capability_close(&process.capabilities, close_handle) == 0);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_NONE);
	TEST_CHECK(wait_token_object_finish(token, WAIT_RESULT_CONDITION));
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_CONDITION);
	TEST_CHECK(wait_token_registration_finish(token, &registration, generation));
	capability_table_destroy(&process.capabilities);

	/* MOVE preserves the derivation node identity observed at bind. */
	capability_table_t target;
	capability_table_init(&process.capabilities, 4);
	capability_table_init(&target, 4);
	cap_handle_t source_handle;
	cap_handle_t moved_handle;
	TEST_CHECK(wait_token_capability_create(&process, rights, flags,
		&source_handle) == 0);
	TEST_CHECK(wait_token_capability_bind(&process, source_handle, &token) == 0);
	TEST_CHECK(wait_token_registration_start(token, &registration, &generation));
	TEST_CHECK(capability_move(&process.capabilities, source_handle, &target,
		rights, flags, &moved_handle) == 0);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_NONE);
	TEST_CHECK(capability_revoke(&target, moved_handle) == 0);
	TEST_CHECK(wait_registration_result(&registration, generation)
		== WAIT_RESULT_REVOKED);
	TEST_CHECK(wait_token_registration_finish(token, &registration, generation));
	capability_table_destroy(&process.capabilities);
	capability_table_destroy(&target);

	/* A prior condition or timeout wins exactly once over later revocation. */
	for(uint32_t winner = 0; winner < 2; winner++) {
		capability_table_init(&process.capabilities, 4);
		cap_handle_t handle;
		TEST_CHECK(wait_token_capability_create(&process, rights, flags,
			&handle) == 0);
		TEST_CHECK(wait_token_capability_bind(&process, handle, &token) == 0);
		TEST_CHECK(wait_token_registration_start(token, &registration,
			&generation));
		wait_result_t result = winner == 0 ? WAIT_RESULT_CONDITION
			: WAIT_RESULT_TIMEOUT;
		TEST_CHECK(wait_token_object_finish(token, result));
		TEST_CHECK(capability_revoke(&process.capabilities, handle) == 0);
		TEST_CHECK(wait_registration_result(&registration, generation) == result);
		TEST_CHECK(wait_token_registration_finish(token, &registration,
			generation));
		capability_table_destroy(&process.capabilities);
	}

	TEST_CHECK(adapter_tokens_allocated - allocated_before == 6);
	TEST_CHECK(adapter_tokens_released - released_before == 6);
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
		.allocate = adapter_token_allocate,
		.free = adapter_token_free,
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
	TEST_CHECK(wait_token_lineage_revoke_test());
	TEST_CHECK(adapter_capability_accounting_test());
	TEST_CHECK(adapter_capability_transfer_accounting_test());

	wait_token_set_test_backend(NULL);
	memory_slice_set_test_backend(NULL);
	capability_set_test_backend(NULL);
	return true;
}
