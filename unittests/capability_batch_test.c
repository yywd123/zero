#include <string.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <pthread.h>

#include <kernel/capability.h>
#include <kernel/resource_account.h>

#include "test.h"

typedef struct test_slice {
	kobject_t object;
	uint32_t releases;
} test_slice_t;

typedef struct batch_account {
	resource_account_t account;
	bool released;
} batch_account_t;

static void batch_account_release(resource_account_t *account) {
	container_of(account, batch_account_t, account)->released = true;
}

static uint64_t batch_account_usage(resource_account_t *account) {
	uint64_t usage = UINT64_MAX;
	if(resource_account_read(account, 0, &usage, NULL) != 0) abort();
	return usage;
}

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

static int reject_precommit(void *context) {
	(*(uint32_t *)context)++;
	return -EAGAIN;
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

typedef struct dependency_race {
	capability_table_t *table;
	cap_handle_t handle;
	capability_dependency_t *dependency;
	_Atomic uint32_t callback_entered;
	_Atomic uint32_t callback_release;
	_Atomic uint32_t cleanup_done;
	int revoke_result;
} dependency_race_t;

static void dependency_wake(void *context, int error) {
	dependency_record_t *record = context;
	record->wakes++;
	record->error = error;
	record->callback_outside_lock = capability_lock_depth == 0;
}

static uint32_t dependency_readers(const capability_dependency_t *dependency) {
	return __atomic_load_n(&dependency->readers, __ATOMIC_ACQUIRE);
}

static void dependency_race_wake(void *context, int error) {
	dependency_race_t *race = context;
	if(error != -EKEYREVOKED) return;
	atomic_store_explicit(&race->callback_entered, 1, memory_order_release);
	while(!atomic_load_explicit(&race->callback_release,
			memory_order_acquire)) { }
}

static void *dependency_revoke_worker(void *context) {
	dependency_race_t *race = context;
	race->revoke_result = capability_revoke(race->table, race->handle);
	return NULL;
}

static void *dependency_cleanup_worker(void *context) {
	dependency_race_t *race = context;
	while(!atomic_load_explicit(&race->callback_entered,
			memory_order_acquire)) { }
	capability_dependency_detach(race->dependency);
	atomic_store_explicit(&race->cleanup_done, 1, memory_order_release);
	return NULL;
}

static bool dependency_deferred_cleanup_race_test(uint64_t rights,
		uint32_t flags) {
	capability_table_t table;
	capability_table_init(&table, 4);
	test_slice_t slice;
	test_slice_init(&slice);
	cap_handle_t handle;
	TEST_CHECK(capability_install(&table, &slice.object, rights, flags,
		&handle) == 0);
	capability_authority_ref_t authority;
	TEST_CHECK(capability_authority_ref_acquire(&table, handle, &authority) == 0);
	capability_dependency_t dependency;
	capability_dependency_init(&dependency);
	dependency_race_t race = {
		.table = &table,
		.handle = handle,
		.dependency = &dependency,
	};
	TEST_CHECK(capability_dependency_attach(&table, handle, &authority,
		dependency_race_wake, &race, &dependency) == 0);
	pthread_t revoke_thread;
	pthread_t cleanup_thread;
	TEST_CHECK(pthread_create(&revoke_thread, NULL, dependency_revoke_worker,
		&race) == 0);
	TEST_CHECK(pthread_create(&cleanup_thread, NULL, dependency_cleanup_worker,
		&race) == 0);
	while(!atomic_load_explicit(&race.callback_entered,
			memory_order_acquire)) { }
	TEST_CHECK(!atomic_load_explicit(&race.cleanup_done, memory_order_acquire));
	atomic_store_explicit(&race.callback_release, 1, memory_order_release);
	TEST_CHECK(pthread_join(revoke_thread, NULL) == 0);
	TEST_CHECK(pthread_join(cleanup_thread, NULL) == 0);
	TEST_CHECK(race.revoke_result == 0 && race.cleanup_done == 1);
	TEST_CHECK(dependency_readers(&dependency) == 0
		&& !dependency.attached);
	capability_authority_ref_release(&authority);
	capability_table_destroy(&table);
	kobject_put(&slice.object);
	TEST_CHECK(slice.releases == 1);
	return true;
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

static bool capability_destroy_aborts_reserved_receive_test(
		uint64_t source_rights, uint32_t source_flags) {
	const uint64_t quota[] = {2};
	batch_account_t source_account = {0};
	batch_account_t target_account = {0};
	TEST_CHECK(resource_account_init(&source_account.account, quota, 1,
		batch_account_release) == 0);
	TEST_CHECK(resource_account_init(&target_account.account, quota, 1,
		batch_account_release) == 0);
	capability_table_t source;
	capability_table_t target;
	capability_table_init(&source, 2);
	capability_table_init(&target, 2);
	capability_table_bind_resource_account(&source, &source_account.account, 0);
	capability_table_bind_resource_account(&target, &target_account.account, 0);
	test_slice_t slice;
	test_slice_init(&slice);
	cap_handle_t handle;
	TEST_CHECK(capability_install(&source, &slice.object, source_rights,
		source_flags, &handle) == 0);
	capability_batch_item_t copy = batch_item(handle, CAP_BATCH_COPY);
	capability_batch_transaction_t transaction;
	TEST_CHECK(capability_batch_prepare(&source, &copy, 1, &transaction) == 0);
	bool published = false;
	TEST_CHECK(capability_batch_commit_send(&transaction, publish_flag,
		&published) == 0 && published);
	capability_batch_receive_t receive;
	cap_handle_t future[CAP_BATCH_MAX_ATTACHMENTS];
	TEST_CHECK(capability_batch_receive_prepare(&transaction, &target, &receive,
		future) == 0 && target.occupied == 1
		&& batch_account_usage(&target_account.account) == 1);

	/* Model target process teardown while IPC receive owns RESERVED slots. */
	capability_table_destroy(&target);
	TEST_CHECK(receive.state == CAP_BATCH_RECEIVE_CLOSED
		&& !transaction.receive_reserved && transaction.active_receive == NULL
		&& target.occupied == 0
		&& batch_account_usage(&target_account.account) == 0);
	capability_batch_discard(&transaction);
	capability_table_destroy(&source);
	kobject_put(&slice.object);
	resource_account_release(&source_account.account);
	resource_account_release(&target_account.account);
	TEST_CHECK(source_account.released && target_account.released
		&& slice.releases == 1);
	return true;
}

static bool capability_consume_ancestor_revoke_test(uint64_t source_rights,
		uint32_t source_flags) {
	capability_table_t table;
	capability_table_init(&table, 4);
	test_slice_t slice;
	test_slice_init(&slice);
	cap_handle_t root;
	cap_handle_t child;
	TEST_CHECK(capability_install(&table, &slice.object, source_rights,
		source_flags, &root) == 0);
	TEST_CHECK(capability_duplicate(&table, root, source_rights,
		source_flags, &child) == 0);
	capability_detach_t detach;
	TEST_CHECK(capability_consume(&table, child, KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, NULL, &detach) == 0);
	TEST_CHECK(capability_revoke(&table, root) == 0);
	capability_detach_release(&detach);
	capability_table_destroy(&table);
	kobject_put(&slice.object);
	TEST_CHECK(slice.releases == 1);
	return true;
}

static bool capability_batch_source_stop_test(uint64_t source_rights,
		uint32_t source_flags) {
	capability_table_t source;
	capability_table_init(&source, 4);
	test_slice_t slice;
	test_slice_init(&slice);
	cap_handle_t handle;
	TEST_CHECK(capability_install(&source, &slice.object, source_rights,
		source_flags, &handle) == 0);
	capability_batch_item_t move = batch_item(handle, CAP_BATCH_MOVE);
	capability_batch_transaction_t transaction;
	TEST_CHECK(capability_batch_prepare(&source, &move, 1, &transaction) == 0);
	capability_table_stop_accepting(&source);
	bool published = false;
	TEST_CHECK(capability_batch_commit_send(&transaction, publish_flag,
		&published) == -EPIPE && !published);
	TEST_CHECK(lookup_slice(&source, handle));
	capability_batch_abort(&transaction);
	capability_table_destroy(&source);
	kobject_put(&slice.object);
	TEST_CHECK(slice.releases == 1);
	return true;
}

typedef struct publication_record {
	uint32_t calls;
	bool inside_lock;
} publication_record_t;

typedef struct publication_terminal_record {
	uint32_t calls;
	int error;
	bool outside_lock;
} publication_terminal_record_t;

static void publication_publish(void *context) {
	publication_record_t *record = context;
	record->calls++;
	record->inside_lock = capability_lock_depth != 0;
}

static void publication_terminal(void *context, int error) {
	publication_terminal_record_t *record = context;
	record->calls++;
	record->error = error;
	record->outside_lock = capability_lock_depth == 0;
}

static int lookup_slice_error(capability_table_t *table, cap_handle_t handle) {
	kobject_t *object = NULL;
	int ret = capability_lookup(table, handle, KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, &object);
	if(ret == 0) kobject_put(object);
	return ret;
}

typedef struct phased_publication_record {
	capability_table_t *table;
	cap_handle_t handle;
	int precommit_result;
	uint32_t precommit_calls;
	uint32_t postcommit_calls;
	bool precommit_reserved;
	bool postcommit_occupied;
} phased_publication_record_t;

static capability_entry_t *phased_publication_entry(
		phased_publication_record_t *record) {
	uint32_t slot = cap_handle_slot(record->handle);
	capability_leaf_t *leaf = record->table->leaves[
		slot >> CAP_TABLE_LEAF_BITS];
	return leaf ? &leaf->entries[slot & (CAP_TABLE_LEAF_ENTRIES - 1)] : NULL;
}

static int phased_publication_precommit(void *context) {
	phased_publication_record_t *record = context;
	record->precommit_calls++;
	capability_entry_t *entry = phased_publication_entry(record);
	record->precommit_reserved = capability_lock_depth != 0 && entry
		&& entry->state == CAP_SLOT_RESERVED
		&& entry->generation == cap_handle_generation(record->handle);
	return record->precommit_result;
}

static void phased_publication_postcommit(void *context) {
	phased_publication_record_t *record = context;
	record->postcommit_calls++;
	capability_entry_t *entry = phased_publication_entry(record);
	record->postcommit_occupied = capability_lock_depth != 0 && entry
		&& entry->state == CAP_SLOT_OCCUPIED
		&& entry->generation == cap_handle_generation(record->handle);
}

static bool capability_publication_phased_test(uint64_t rights) {
	for(uint32_t case_index = 0; case_index < 3; case_index++) {
		capability_table_t table;
		capability_table_init(&table, 4);
		test_slice_t slice;
		test_slice_init(&slice);
		capability_publication_transaction_t publication;
		capability_publication_init(&publication);
		TEST_CHECK(capability_publication_add_install(&publication, &table,
			&slice.object, rights, 0) == 0);
		cap_handle_t handles[CAP_PUBLICATION_MAX_INSTALLS];
		cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
		TEST_CHECK(capability_publication_prepare(&publication, handles, futures)
			== 0);
		phased_publication_record_t record = {
			.table = &table,
			.handle = handles[0],
			.precommit_result = case_index == 1 ? -EAGAIN
				: case_index == 2 ? 1 : 0,
		};
		int ret = capability_publication_commit_phased(&publication,
			phased_publication_precommit, &record,
			phased_publication_postcommit, &record);
		if(case_index == 0) {
			TEST_CHECK(ret == 0 && record.precommit_calls == 1
				&& record.postcommit_calls == 1 && record.precommit_reserved
				&& record.postcommit_occupied);
			TEST_CHECK(lookup_slice_error(&table, handles[0]) == 0);
		} else {
			TEST_CHECK(ret == (case_index == 1 ? -EAGAIN : -EIO)
				&& record.precommit_calls == 1 && record.postcommit_calls == 0
				&& record.precommit_reserved
				&& publication.state == CAP_PUBLICATION_PREPARED);
			TEST_CHECK(lookup_slice_error(&table, handles[0]) == -EAGAIN);
			capability_publication_abort(&publication, ret);
		}
		capability_table_destroy(&table);
		kobject_put(&slice.object);
		TEST_CHECK(slice.releases == 1);
	}

	capability_table_t stopped;
	capability_table_init(&stopped, 4);
	test_slice_t stopped_slice;
	test_slice_init(&stopped_slice);
	capability_publication_transaction_t stopped_publication;
	capability_publication_init(&stopped_publication);
	TEST_CHECK(capability_publication_add_install(&stopped_publication, &stopped,
		&stopped_slice.object, rights, 0) == 0);
	cap_handle_t stopped_handles[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t stopped_futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&stopped_publication,
		stopped_handles, stopped_futures) == 0);
	phased_publication_record_t stopped_record = {
		.table = &stopped,
		.handle = stopped_handles[0],
	};
	capability_table_stop_accepting(&stopped);
	TEST_CHECK(capability_publication_commit_phased(&stopped_publication,
		phased_publication_precommit, &stopped_record,
		phased_publication_postcommit, &stopped_record) == -EPIPE);
	TEST_CHECK(stopped_record.precommit_calls == 0
		&& stopped_record.postcommit_calls == 0);
	capability_publication_abort(&stopped_publication, -EPIPE);
	capability_table_destroy(&stopped);
	kobject_put(&stopped_slice.object);
	TEST_CHECK(stopped_slice.releases == 1);
	return true;
}

static bool capability_publication_first_slice_test(uint64_t rights) {
	capability_table_t manager;
	capability_table_t target;
	capability_table_init(&manager, 8);
	capability_table_init(&target, 8);
	test_slice_t manager_visible;
	test_slice_t target_visible;
	test_slice_t reused;
	test_slice_init(&manager_visible);
	test_slice_init(&target_visible);
	test_slice_init(&reused);
	capability_publication_reservation_set_t future_set;
	capability_publication_reservation_set_init(&future_set);
	capability_publication_transaction_t publication;
	capability_publication_init(&publication);
	TEST_CHECK(capability_publication_add_install(&publication, &manager,
		&manager_visible.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_install(&publication, &target,
		&target_visible.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_future(&publication, &future_set,
		&manager, 1) == 0);
	TEST_CHECK(capability_publication_add_future(&publication, &future_set,
		&target, 2) == 0);
	cap_handle_t visible[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t future[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&publication, visible, future) == 0);
	TEST_CHECK(lookup_slice_error(&manager, visible[0]) == -EAGAIN);
	TEST_CHECK(lookup_slice_error(&target, visible[1]) == -EAGAIN);
	TEST_CHECK(lookup_slice_error(&manager, future[0]) == -EAGAIN);
	TEST_CHECK(lookup_slice_error(&target, future[1]) == -EAGAIN);
	publication_record_t record = {0};
	TEST_CHECK(capability_publication_commit(&publication, publication_publish,
		&record) == 0);
	TEST_CHECK(record.calls == 1 && record.inside_lock);
	TEST_CHECK(lookup_slice_error(&manager, visible[0]) == 0);
	TEST_CHECK(lookup_slice_error(&target, visible[1]) == 0);
	TEST_CHECK(lookup_slice_error(&manager, future[0]) == -EAGAIN);
	TEST_CHECK(lookup_slice_error(&target, future[1]) == -EAGAIN);
	TEST_CHECK(future_set.state == CAP_PUBLICATION_RESERVATION_PREPARED
		&& future_set.count == 2);

	uint32_t old_slot = cap_handle_slot(future[1]);
	uint32_t old_generation = cap_handle_generation(future[1]);
	capability_publication_reservation_set_abort(&future_set, -ECANCELED);
	TEST_CHECK(lookup_slice_error(&manager, future[0]) == -ECANCELED);
	TEST_CHECK(lookup_slice_error(&target, future[1]) == -ECANCELED);
	TEST_CHECK(manager.occupied == 1 && target.occupied == 1);
	target.allocation_hint = old_slot;
	cap_handle_t reused_handle;
	TEST_CHECK(capability_install(&target, &reused.object, rights, 0,
		&reused_handle) == 0);
	TEST_CHECK(cap_handle_slot(reused_handle) == old_slot);
	TEST_CHECK(cap_handle_generation(reused_handle) == old_generation + 1);
	TEST_CHECK(lookup_slice_error(&target, future[1]) == -ESTALE);
	TEST_CHECK(lookup_slice_error(&target, reused_handle) == 0);
	TEST_CHECK(capability_publication_commit(&publication, publication_publish,
		&record) == -EINVAL && record.calls == 1);

	capability_table_destroy(&manager);
	capability_table_destroy(&target);
	kobject_put(&manager_visible.object);
	kobject_put(&target_visible.object);
	kobject_put(&reused.object);
	TEST_CHECK(manager_visible.releases == 1 && target_visible.releases == 1
		&& reused.releases == 1);
	return true;
}

static bool capability_publication_destroy_abort_test(uint64_t rights) {
	capability_table_t manager;
	capability_table_t target;
	capability_table_init(&manager, 4);
	capability_table_init(&target, 4);
	test_slice_t visible;
	test_slice_init(&visible);
	capability_publication_reservation_set_t future_set;
	capability_publication_reservation_set_init(&future_set);
	capability_publication_transaction_t publication;
	capability_publication_init(&publication);
	TEST_CHECK(capability_publication_add_install(&publication, &manager,
		&visible.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_future(&publication, &future_set,
		&manager, 1) == 0);
	TEST_CHECK(capability_publication_add_future(&publication, &future_set,
		&target, 2) == 0);
	cap_handle_t visible_handles[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t future[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&publication, visible_handles,
		future) == 0);
	publication_record_t record = {0};
	TEST_CHECK(capability_publication_commit(&publication, publication_publish,
		&record) == 0 && record.calls == 1);
	capability_table_destroy(&target);
	TEST_CHECK(future_set.state == CAP_PUBLICATION_RESERVATION_ABORTED
		&& future_set.terminal_error == -ECANCELED);
	TEST_CHECK(lookup_slice_error(&manager, future[0]) == -ECANCELED);
	TEST_CHECK(lookup_slice_error(&target, future[1]) == -EBADF);
	TEST_CHECK(lookup_slice_error(&manager, visible_handles[0]) == 0);
	capability_table_destroy(&manager);
	kobject_put(&visible.object);
	TEST_CHECK(visible.releases == 1);
	return true;
}

static bool capability_publication_consume_adopt_test(uint64_t rights,
		uint32_t flags) {
	capability_table_t manager;
	capability_table_t target;
	capability_table_init(&manager, 8);
	capability_table_init(&target, 8);
	test_slice_t proposal;
	test_slice_t manager_output;
	test_slice_t target_output;
	test_slice_init(&proposal);
	test_slice_init(&manager_output);
	test_slice_init(&target_output);
	capability_publication_reservation_set_t future_set;
	capability_publication_reservation_set_init(&future_set);
	capability_publication_transaction_t propose;
	capability_publication_init(&propose);
	TEST_CHECK(capability_publication_add_install(&propose, &manager,
		&proposal.object, rights, flags) == 0);
	TEST_CHECK(capability_publication_add_future(&propose, &future_set,
		&manager, 11) == 0);
	TEST_CHECK(capability_publication_add_future(&propose, &future_set,
		&target, 12) == 0);
	cap_handle_t proposal_handles[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t future[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&propose, proposal_handles,
		future) == 0);
	publication_record_t propose_record = {0};
	TEST_CHECK(capability_publication_commit(&propose, publication_publish,
		&propose_record) == 0 && propose_record.calls == 1);
	capability_authority_ref_t authority;
	TEST_CHECK(capability_authority_ref_acquire(&manager, proposal_handles[0],
		&authority) == 0);

	capability_publication_transaction_t commit;
	capability_publication_init(&commit);
	TEST_CHECK(capability_publication_add_consume(&commit, &manager,
		proposal_handles[0], KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, &authority) == 0);
	TEST_CHECK(capability_publication_adopt(&commit, &future_set) == 0);
	TEST_CHECK(capability_publication_add_adopted_install(&commit, 11,
		&manager_output.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_adopted_install(&commit, 12,
		&target_output.object, rights, 0) == 0);
	cap_handle_t adopted[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t unused[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&commit, adopted, unused) == 0);
	TEST_CHECK(adopted[0] == future[0] && adopted[1] == future[1]);
	TEST_CHECK(lookup_slice_error(&manager, proposal_handles[0]) == 0);
	TEST_CHECK(lookup_slice_error(&manager, future[0]) == -EAGAIN);
	TEST_CHECK(lookup_slice_error(&target, future[1]) == -EAGAIN);
	publication_record_t commit_record = {0};
	TEST_CHECK(capability_publication_commit(&commit, publication_publish,
		&commit_record) == 0 && commit_record.calls == 1);
	TEST_CHECK(future_set.state == CAP_PUBLICATION_RESERVATION_ADOPTED);
	TEST_CHECK(lookup_slice_error(&manager, proposal_handles[0]) == -ESTALE);
	TEST_CHECK(lookup_slice_error(&manager, future[0]) == 0);
	TEST_CHECK(lookup_slice_error(&target, future[1]) == 0);
	capability_authority_ref_release(&authority);
	capability_table_destroy(&manager);
	capability_table_destroy(&target);
	kobject_put(&proposal.object);
	kobject_put(&manager_output.object);
	kobject_put(&target_output.object);
	TEST_CHECK(proposal.releases == 1 && manager_output.releases == 1
		&& target_output.releases == 1);
	return true;
}

static bool capability_publication_admission_test(uint64_t rights) {
	capability_table_t manager;
	capability_table_t target;
	capability_table_init(&manager, 8);
	capability_table_init(&target, 8);
	test_slice_t proposal;
	test_slice_t manager_output;
	test_slice_t target_output;
	test_slice_init(&proposal);
	test_slice_init(&manager_output);
	test_slice_init(&target_output);
	capability_publication_reservation_set_t set;
	capability_publication_reservation_set_init(&set);
	publication_terminal_record_t terminal = {0};
	capability_publication_reservation_set_set_terminal(&set,
		publication_terminal, &terminal);
	capability_publication_transaction_t propose;
	capability_publication_init(&propose);
	TEST_CHECK(capability_publication_add_install(&propose, &manager,
		&proposal.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_future(&propose, &set, &manager, 1)
		== 0);
	TEST_CHECK(capability_publication_add_future(&propose, &set, &target, 2)
		== 0);
	cap_handle_t visible[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t future[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&propose, visible, future) == 0);
	publication_record_t publish_record = {0};
	TEST_CHECK(capability_publication_commit(&propose, publication_publish,
		&publish_record) == 0);
	capability_authority_ref_t authority;
	TEST_CHECK(capability_authority_ref_acquire(&manager, visible[0], &authority)
		== 0);
	capability_publication_transaction_t commit;
	capability_publication_init(&commit);
	TEST_CHECK(capability_publication_add_consume(&commit, &manager, visible[0],
		KOBJECT_TYPE_MEMORY_SLICE, CAP_RIGHT_MEMORY_MAP, &authority) == 0);
	TEST_CHECK(capability_publication_adopt(&commit, &set) == 0);
	TEST_CHECK(capability_publication_add_adopted_install(&commit, 1,
		&manager_output.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_adopted_install(&commit, 2,
		&target_output.object, rights, 0) == 0);
	cap_handle_t adopted[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t unused[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&commit, adopted, unused) == 0);
	publication_record_t admission = {0};
	TEST_CHECK(capability_publication_admit(&commit, publication_publish,
		&admission) == 0);
	TEST_CHECK(admission.calls == 1 && admission.inside_lock
		&& commit.state == CAP_PUBLICATION_ADMITTED);
	TEST_CHECK(lookup_slice_error(&manager, visible[0]) == -EAGAIN);
	TEST_CHECK(capability_publication_admit(&commit, publication_publish,
		&admission) == -EINPROGRESS);
	capability_publication_abort_admitted(&commit, -ECANCELED);
	TEST_CHECK(terminal.calls == 1 && terminal.error == -ECANCELED
		&& terminal.outside_lock);
	TEST_CHECK(lookup_slice_error(&manager, visible[0]) == -ECANCELED);
	TEST_CHECK(lookup_slice_error(&manager, future[0]) == -ECANCELED);
	TEST_CHECK(lookup_slice_error(&target, future[1]) == -ECANCELED);
	capability_authority_ref_release(&authority);
	capability_table_destroy(&manager);
	capability_table_destroy(&target);
	kobject_put(&proposal.object);
	kobject_put(&manager_output.object);
	kobject_put(&target_output.object);
	TEST_CHECK(proposal.releases == 1 && manager_output.releases == 1
		&& target_output.releases == 1);
	return true;
}

static bool capability_publication_admitted_destroy_test(uint64_t rights) {
	capability_table_t manager;
	capability_table_t target;
	capability_table_init(&manager, 8);
	capability_table_init(&target, 8);
	test_slice_t proposal;
	test_slice_t manager_output;
	test_slice_t target_output;
	test_slice_init(&proposal);
	test_slice_init(&manager_output);
	test_slice_init(&target_output);
	capability_publication_reservation_set_t set;
	capability_publication_reservation_set_init(&set);
	capability_publication_transaction_t propose;
	capability_publication_init(&propose);
	TEST_CHECK(capability_publication_add_install(&propose, &manager,
		&proposal.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_future(&propose, &set, &manager, 1)
		== 0);
	TEST_CHECK(capability_publication_add_future(&propose, &set, &target, 2)
		== 0);
	cap_handle_t visible[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t future[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&propose, visible, future) == 0);
	publication_record_t record = {0};
	TEST_CHECK(capability_publication_commit(&propose, publication_publish,
		&record) == 0);
	capability_authority_ref_t authority;
	TEST_CHECK(capability_authority_ref_acquire(&manager, visible[0], &authority)
		== 0);
	capability_publication_transaction_t commit;
	capability_publication_init(&commit);
	TEST_CHECK(capability_publication_add_consume(&commit, &manager, visible[0],
		KOBJECT_TYPE_MEMORY_SLICE, CAP_RIGHT_MEMORY_MAP, &authority) == 0);
	TEST_CHECK(capability_publication_adopt(&commit, &set) == 0);
	TEST_CHECK(capability_publication_add_adopted_install(&commit, 1,
		&manager_output.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_adopted_install(&commit, 2,
		&target_output.object, rights, 0) == 0);
	cap_handle_t adopted[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t unused[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&commit, adopted, unused) == 0);
	TEST_CHECK(capability_publication_admit(&commit, publication_publish,
		&record) == 0);
	capability_table_destroy(&target);
	TEST_CHECK(commit.state == CAP_PUBLICATION_ABORTED
		&& set.state == CAP_PUBLICATION_RESERVATION_ABORTED);
	TEST_CHECK(lookup_slice_error(&manager, visible[0]) == -ECANCELED);
	TEST_CHECK(lookup_slice_error(&manager, future[0]) == -ECANCELED);
	capability_authority_ref_release(&authority);
	capability_table_destroy(&manager);
	kobject_put(&proposal.object);
	kobject_put(&manager_output.object);
	kobject_put(&target_output.object);
	TEST_CHECK(proposal.releases == 1 && manager_output.releases == 1
		&& target_output.releases == 1);
	return true;
}

static bool capability_publication_owner_exclusion_test(uint64_t rights) {
	capability_table_t table;
	capability_table_init(&table, 8);
	test_slice_t proposal;
	test_slice_t output;
	test_slice_init(&proposal);
	test_slice_init(&output);
	capability_publication_reservation_set_t set;
	capability_publication_reservation_set_init(&set);
	capability_publication_transaction_t first;
	capability_publication_transaction_t second;
	capability_publication_init(&first);
	capability_publication_init(&second);
	TEST_CHECK(capability_publication_add_future(&first, &set, &table, 1) == 0);
	TEST_CHECK(capability_publication_add_future(&second, &set, &table, 2)
		== -EINVAL);
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	TEST_CHECK(capability_publication_prepare(&first, installs, futures) == 0);
	capability_publication_abort(&first, -ECANCELED);
	TEST_CHECK(lookup_slice_error(&table, futures[0]) == -ECANCELED);

	capability_publication_reservation_set_init(&set);
	capability_publication_init(&first);
	TEST_CHECK(capability_publication_add_install(&first, &table,
		&proposal.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_add_future(&first, &set, &table, 1) == 0);
	TEST_CHECK(capability_publication_prepare(&first, installs, futures) == 0);
	publication_record_t record = {0};
	TEST_CHECK(capability_publication_commit(&first, publication_publish,
		&record) == 0);
	capability_publication_init(&first);
	capability_publication_init(&second);
	TEST_CHECK(capability_publication_adopt(&first, &set) == 0);
	TEST_CHECK(capability_publication_add_adopted_install(&first, 1,
		&output.object, rights, 0) == 0);
	TEST_CHECK(capability_publication_prepare(&first, installs, futures) == 0);
	TEST_CHECK(capability_publication_adopt(&second, &set) == -EINVAL);
	capability_table_destroy(&table);
	TEST_CHECK(first.state == CAP_PUBLICATION_ABORTED
		&& set.state == CAP_PUBLICATION_RESERVATION_ABORTED);
	kobject_put(&proposal.object);
	kobject_put(&output.object);
	TEST_CHECK(proposal.releases == 1 && output.releases == 1);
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
	TEST_CHECK(dependency_deferred_cleanup_race_test(source_rights,
		source_flags));
	TEST_CHECK(capability_destroy_aborts_reserved_receive_test(source_rights,
		source_flags));
	TEST_CHECK(capability_consume_ancestor_revoke_test(source_rights,
		source_flags));
	TEST_CHECK(capability_batch_source_stop_test(source_rights, source_flags));
	TEST_CHECK(capability_publication_first_slice_test(
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE));
	TEST_CHECK(capability_publication_phased_test(
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE));
	TEST_CHECK(capability_publication_destroy_abort_test(
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE));
	TEST_CHECK(capability_publication_consume_adopt_test(source_rights,
		source_flags));
	TEST_CHECK(capability_publication_admission_test(source_rights));
	TEST_CHECK(capability_publication_admitted_destroy_test(source_rights));
	TEST_CHECK(capability_publication_owner_exclusion_test(
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE));

	/* MOVE escrow retains the source charge, then commits it without charging
	 * a full common ancestor a second time. */
	const uint64_t cap_quota[] = {1};
	batch_account_t cap_root = {0};
	batch_account_t cap_source = {0};
	batch_account_t cap_target = {0};
	TEST_CHECK(resource_account_init(&cap_root.account, cap_quota, 1,
		batch_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&cap_source.account,
		&cap_root.account, cap_quota, 1, batch_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&cap_target.account,
		&cap_root.account, cap_quota, 1, batch_account_release) == 0);
	capability_table_t accounted_source;
	capability_table_t accounted_target;
	capability_table_init(&accounted_source, 2);
	capability_table_init(&accounted_target, 2);
	capability_table_bind_resource_account(&accounted_source,
		&cap_source.account, 0);
	capability_table_bind_resource_account(&accounted_target,
		&cap_target.account, 0);
	test_slice_t accounted_slice;
	test_slice_init(&accounted_slice);
	cap_handle_t accounted_handle;
	TEST_CHECK(capability_install(&accounted_source, &accounted_slice.object,
		source_rights, source_flags, &accounted_handle) == 0);
	capability_batch_item_t accounted_move = batch_item(accounted_handle,
		CAP_BATCH_MOVE);
	capability_batch_transaction_t accounted_transaction;
	TEST_CHECK(capability_batch_prepare(&accounted_source, &accounted_move, 1,
		&accounted_transaction) == 0);
	bool accounted_published = false;
	TEST_CHECK(capability_batch_commit_send(&accounted_transaction, publish_flag,
		&accounted_published) == 0 && accounted_published);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 1);
	capability_batch_receive_t accounted_receive;
	cap_handle_t accounted_future[CAP_BATCH_MAX_ATTACHMENTS];
	TEST_CHECK(capability_batch_receive_prepare(&accounted_transaction,
		&accounted_target, &accounted_receive, accounted_future) == 0);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 1
		&& batch_account_usage(&cap_target.account) == 1);
	uint32_t rejected_precommits = 0;
	accounted_published = false;
	TEST_CHECK(capability_batch_receive_commit_phased(&accounted_receive,
		reject_precommit, &rejected_precommits, publish_flag,
		&accounted_published) == -EAGAIN);
	TEST_CHECK(rejected_precommits == 1 && !accounted_published
		&& accounted_receive.state == CAP_BATCH_RECEIVE_RESERVED);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 1
		&& batch_account_usage(&cap_target.account) == 1);
	capability_batch_receive_abort(&accounted_receive);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 1
		&& batch_account_usage(&cap_target.account) == 0);
	TEST_CHECK(capability_batch_receive_prepare(&accounted_transaction,
		&accounted_target, &accounted_receive, accounted_future) == 0);
	accounted_published = false;
	TEST_CHECK(capability_batch_receive_commit(&accounted_receive, publish_flag,
		&accounted_published) == 0 && accounted_published);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 0
		&& batch_account_usage(&cap_target.account) == 1);
	TEST_CHECK(lookup_slice(&accounted_target, accounted_future[0]));
	capability_table_destroy(&accounted_source);
	capability_table_destroy(&accounted_target);
	kobject_put(&accounted_slice.object);
	resource_account_release(&cap_source.account);
	resource_account_release(&cap_target.account);
	resource_account_release(&cap_root.account);
	TEST_CHECK(cap_root.released && cap_source.released && cap_target.released
		&& accounted_slice.releases == 1);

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
