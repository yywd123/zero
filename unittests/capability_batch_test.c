#include <string.h>
#include <stdatomic.h>
#include <stdlib.h>

#include <kernel/capability.h>

#include "test.h"

typedef struct test_slice {
	kobject_t object;
	uint32_t releases;
} test_slice_t;

static atomic_flag capability_mutex = ATOMIC_FLAG_INIT;
static _Thread_local uint32_t capability_lock_depth;

void capability_host_lock(void) {
	if(capability_lock_depth++ != 0) return;
	while(atomic_flag_test_and_set_explicit(&capability_mutex,
		memory_order_acquire)) {}
}

void capability_host_unlock(void) {
	if(--capability_lock_depth != 0) return;
	atomic_flag_clear_explicit(&capability_mutex, memory_order_release);
}

void *capability_host_allocate(size_t size) {
	return malloc(size);
}

void capability_host_free(void *allocation) {
	free(allocation);
}

static void test_slice_release(kobject_t *base) {
	test_slice_t *slice = container_of(base, test_slice_t, object);
	slice->releases++;
}

static void test_slice_init(test_slice_t *slice) {
	memset(slice, 0, sizeof(*slice));
	kobject_init(&slice->object, KOBJECT_TYPE_MEMORY_SLICE, test_slice_release);
}

static void publish_flag(void *context) {
	*(bool *)context = true;
}

static bool lookup_slice(capability_table_t *table, cap_handle_t handle) {
	kobject_t *object = NULL;
	int ret = capability_lookup(table, handle, KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, &object);
	if(ret == 0) kobject_put(object);
	return ret == 0;
}

static capability_batch_item_t batch_item(cap_handle_t source,
		capability_batch_mode_t mode) {
	return (capability_batch_item_t) {
		.source = source,
		.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE,
		.flags = 0,
		.mode = mode,
	};
}

typedef struct dependency_record {
	uint32_t wakes;
	int error;
	bool callback_outside_lock;
} dependency_record_t;

static void dependency_wake(void *context, int error) {
	dependency_record_t *record = context;
	record->wakes++;
	record->error = error;
	record->callback_outside_lock = capability_lock_depth == 0;
}

static bool dependency_observer_test(uint64_t source_rights,
		uint32_t source_flags) {
	for(uint32_t operation = 0; operation < 4; operation++) {
		capability_table_t source;
		capability_table_t target;
		capability_table_init(&source, 4);
		capability_table_init(&target, 4);
		test_slice_t slice;
		test_slice_init(&slice);
		cap_handle_t handle;
		TEST_CHECK(capability_install(&source, &slice.object, source_rights,
			source_flags, &handle) == 0);
		capability_authority_ref_t authority;
		TEST_CHECK(capability_authority_ref_acquire(&source, handle,
			&authority) == 0);
		capability_dependency_t dependency;
		capability_dependency_init(&dependency);
		dependency_record_t record = {0};
		TEST_CHECK(capability_dependency_attach(&source, handle, &authority,
			dependency_wake, &record, &dependency) == 0);
		if(operation == 0)
			TEST_CHECK(capability_close(&source, handle) == 0);
		else if(operation == 1) {
			cap_handle_t moved;
			TEST_CHECK(capability_move(&source, handle, &target, source_rights,
				source_flags, &moved) == 0);
		} else if(operation == 2) {
			TEST_CHECK(capability_revoke(&source, handle) == 0);
		} else {
			capability_table_destroy(&source);
		}
		int expected = operation == 0 ? -EBADF
			: operation == 1 ? -ESTALE
			: operation == 2 ? -EKEYREVOKED : -EBADF;
		TEST_CHECK(record.wakes == 1 && record.error == expected
			&& record.callback_outside_lock);
		TEST_CHECK(capability_dependency_error(&dependency) == expected);
		TEST_CHECK(capability_authority_validate_frozen(&source, handle,
			&authority) == expected);
		capability_dependency_t retry;
		capability_dependency_init(&retry);
		TEST_CHECK(capability_dependency_attach(&source, handle, &authority,
			dependency_wake, &record, &retry) == expected);
		capability_dependency_detach(&dependency);
		capability_authority_ref_release(&authority);
		if(operation != 3) capability_table_destroy(&source);
		capability_table_destroy(&target);
		kobject_put(&slice.object);
		TEST_CHECK(slice.releases == 1);
	}
	return true;
}

bool capability_batch_test(void) {
	const capability_test_backend_t backend = {
		.allocate = capability_host_allocate,
		.free = capability_host_free,
		.lock = capability_host_lock,
		.unlock = capability_host_unlock,
	};
	capability_set_test_backend(&backend);
	const uint64_t source_rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE
		| CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE;
	const uint32_t source_flags = CAP_ENTRY_TRANSFERABLE
		| CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE;
	TEST_CHECK(dependency_observer_test(source_rights, source_flags));

	/* A failed send revalidation moves none of the batch. */
	capability_table_t source;
	capability_table_init(&source, 16);
	test_slice_t first;
	test_slice_t second;
	test_slice_init(&first);
	test_slice_init(&second);
	cap_handle_t first_handle;
	cap_handle_t second_handle;
	TEST_CHECK(capability_install(&source, &first.object, source_rights,
		source_flags, &first_handle) == 0);
	TEST_CHECK(capability_install(&source, &second.object, source_rights,
		source_flags, &second_handle) == 0);
	capability_batch_item_t two_moves[] = {
		batch_item(first_handle, CAP_BATCH_MOVE),
		batch_item(second_handle, CAP_BATCH_MOVE),
	};
	capability_batch_transaction_t transaction;
	TEST_CHECK(capability_batch_prepare(&source, two_moves, 2, &transaction) == 0);
	TEST_CHECK(capability_close(&source, second_handle) == 0);
	bool published = false;
	TEST_CHECK(capability_batch_commit_send(&transaction, publish_flag,
		&published) != 0);
	TEST_CHECK(!published);
	TEST_CHECK(lookup_slice(&source, first_handle));
	capability_batch_abort(&transaction);

	/* Prepare/abort is a MOVE rollback and leaves the source visible. */
	capability_batch_item_t move = batch_item(first_handle, CAP_BATCH_MOVE);
	TEST_CHECK(capability_batch_prepare(&source, &move, 1, &transaction) == 0);
	capability_batch_abort(&transaction);
	TEST_CHECK(lookup_slice(&source, first_handle));

	/* Duplicate handles, nodes, and ancestor/descendant pairs are rejected. */
	capability_batch_item_t duplicate[] = {move, move};
	TEST_CHECK(capability_batch_prepare(&source, duplicate, 2, &transaction)
		== -EINVAL);
	cap_handle_t child_handle;
	TEST_CHECK(capability_duplicate(&source, first_handle, source_rights,
		source_flags, &child_handle) == 0);
	capability_batch_item_t overlap[] = {
		batch_item(first_handle, CAP_BATCH_COPY),
		batch_item(child_handle, CAP_BATCH_COPY),
	};
	TEST_CHECK(capability_batch_prepare(&source, overlap, 2, &transaction)
		== -EINVAL);

	/* Target quota failure reserves nothing and leaves escrow discardable. */
	capability_batch_item_t copies[] = {
		batch_item(first_handle, CAP_BATCH_COPY),
		batch_item(child_handle, CAP_BATCH_COPY),
	};
	/* Siblings are required because ancestor overlap is intentionally invalid. */
	cap_handle_t sibling_handle;
	TEST_CHECK(capability_duplicate(&source, first_handle, source_rights,
		source_flags, &sibling_handle) == 0);
	copies[0] = batch_item(child_handle, CAP_BATCH_COPY);
	copies[1] = batch_item(sibling_handle, CAP_BATCH_COPY);
	TEST_CHECK(capability_batch_prepare(&source, copies, 2, &transaction) == 0);
	published = false;
	TEST_CHECK(capability_batch_commit_send(&transaction, publish_flag,
		&published) == 0);
	TEST_CHECK(published);
	capability_table_t tiny_target;
	capability_table_init(&tiny_target, 1);
	capability_batch_receive_t receive;
	cap_handle_t future[CAP_BATCH_MAX_ATTACHMENTS] = {0};
	TEST_CHECK(capability_batch_receive_prepare(&transaction, &tiny_target,
		&receive, future) == -EDQUOT);
	TEST_CHECK(tiny_target.occupied == 0);
	capability_batch_discard(&transaction);
	capability_table_destroy(&tiny_target);

	/* Exhausted physical slots fail independently of quota accounting. */
	TEST_CHECK(capability_batch_prepare(&source, &copies[0], 1,
		&transaction) == 0);
	published = false;
	TEST_CHECK(capability_batch_commit_send(&transaction, publish_flag,
		&published) == 0 && published);
	capability_table_t full_target;
	capability_table_init(&full_target, CAP_TABLE_MAX_SLOTS - 1);
	for(uint32_t root = 0; root < CAP_TABLE_ROOT_ENTRIES; root++) {
		full_target.leaves[root] = capability_host_allocate(
			sizeof(*full_target.leaves[root]));
		TEST_CHECK(full_target.leaves[root] != NULL);
		memset(full_target.leaves[root], 0, sizeof(*full_target.leaves[root]));
		for(uint32_t index = 0; index < CAP_TABLE_LEAF_ENTRIES; index++)
			full_target.leaves[root]->entries[index].state = CAP_SLOT_RETIRED;
	}
	TEST_CHECK(capability_batch_receive_prepare(&transaction, &full_target,
		&receive, future) == -ENOSPC);
	TEST_CHECK(full_target.occupied == 0);
	capability_batch_discard(&transaction);
	capability_table_destroy(&full_target);

	/* Future handles are unlookupable until all escrow nodes commit together. */
	move = batch_item(first_handle, CAP_BATCH_MOVE);
	TEST_CHECK(capability_batch_prepare(&source, &move, 1, &transaction) == 0);
	published = false;
	TEST_CHECK(capability_batch_commit_send(&transaction, publish_flag,
		&published) == 0 && published);
	TEST_CHECK(!lookup_slice(&source, first_handle));
	capability_table_t target;
	capability_table_init(&target, 8);
	TEST_CHECK(capability_batch_receive_prepare(&transaction, &target,
		&receive, future) == 0);
	kobject_t *object = NULL;
	TEST_CHECK(capability_lookup(&target, future[0], KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, &object) == -EAGAIN);
	capability_table_stop_accepting(&target);
	published = false;
	TEST_CHECK(capability_batch_receive_commit(&receive, publish_flag,
		&published) == -EPIPE && !published);
	TEST_CHECK(capability_lookup(&target, future[0], KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, &object) == -EAGAIN);
	capability_batch_receive_abort(&receive);
	capability_batch_discard(&transaction);
	capability_table_destroy(&target);

	/* A fresh accepting target can still atomically install escrow. */
	move = batch_item(child_handle, CAP_BATCH_MOVE);
	TEST_CHECK(capability_batch_prepare(&source, &move, 1, &transaction) == 0);
	published = false;
	TEST_CHECK(capability_batch_commit_send(&transaction, publish_flag,
		&published) == 0 && published);
	capability_table_init(&target, 8);
	TEST_CHECK(capability_batch_receive_prepare(&transaction, &target,
		&receive, future) == 0);
	published = false;
	TEST_CHECK(capability_batch_receive_commit(&receive, publish_flag,
		&published) == 0 && published);
	TEST_CHECK(lookup_slice(&target, future[0]));

	capability_table_destroy(&source);
	capability_table_destroy(&target);
	kobject_put(&first.object);
	kobject_put(&second.object);
	TEST_CHECK(first.releases == 1);
	TEST_CHECK(second.releases == 1);
	capability_set_test_backend(NULL);
	return true;
}
