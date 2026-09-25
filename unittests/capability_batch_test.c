#include <string.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <pthread.h>

#include <kernel/capability.h>
#include <kernel/resource_account.h>

#include "test.h"

static _Thread_local uint32_t capability_lock_depth;

typedef struct test_slice {
	kobject_t object;
	uint32_t releases;
	bool release_outside_lock;
} test_slice_t;

typedef struct batch_account {
	resource_account_t account;
	bool released;
	bool release_outside_lock;
	uint64_t usage_at_release;
	uint64_t reservations_at_release;
} batch_account_t;

static void batch_account_release(resource_account_t *account) {
	batch_account_t *record = container_of(account, batch_account_t, account);
	record->released = true;
	record->release_outside_lock = capability_lock_depth == 0;
	record->usage_at_release = __atomic_load_n(&account->usage[0],
		__ATOMIC_RELAXED);
	record->reservations_at_release = __atomic_load_n(
		&account->reservations[0], __ATOMIC_RELAXED);
}

static uint64_t batch_account_usage(resource_account_t *account) {
	uint64_t usage = UINT64_MAX;
	if(resource_account_read(account, 0, &usage, NULL) != 0) abort();
	return usage;
}

static atomic_flag capability_mutex = ATOMIC_FLAG_INIT;
static _Atomic size_t capability_allocations;
static _Atomic size_t capability_frees;
static size_t capability_allocation_fail_after = SIZE_MAX;

typedef enum cap_race_actor {
	CAP_RACE_NONE,
	CAP_RACE_INSTALL,
	CAP_RACE_ABORT,
	CAP_RACE_DISCARD,
	CAP_RACE_DESTROY,
	CAP_RACE_REVOKE,
} cap_race_actor_t;

typedef struct cap_race_gate {
	pthread_mutex_t mutex;
	pthread_cond_t condition;
	const cap_race_actor_t *order;
	size_t count;
	size_t arrived;
	size_t turn;
	bool launched;
	bool cancelled;
} cap_race_gate_t;

static cap_race_gate_t *active_cap_race;
static _Thread_local cap_race_actor_t cap_race_actor;
static _Thread_local bool cap_race_admitted;

static void cap_race_wait_for_turn(cap_race_gate_t *race) {
	if(pthread_mutex_lock(&race->mutex) != 0) abort();
	race->arrived++;
	if(pthread_cond_broadcast(&race->condition) != 0) abort();
	while(race->arrived != race->count
			|| race->order[race->turn] != cap_race_actor)
		if(pthread_cond_wait(&race->condition, &race->mutex) != 0) abort();
	cap_race_admitted = true;
	if(pthread_mutex_unlock(&race->mutex) != 0) abort();
}

static void cap_race_complete_turn(cap_race_gate_t *race) {
	if(pthread_mutex_lock(&race->mutex) != 0) abort();
	if(!cap_race_admitted || race->turn >= race->count
			|| race->order[race->turn] != cap_race_actor) abort();
	race->turn++;
	cap_race_actor = CAP_RACE_NONE;
	cap_race_admitted = false;
	if(pthread_cond_broadcast(&race->condition) != 0) abort();
	if(pthread_mutex_unlock(&race->mutex) != 0) abort();
}

void capability_host_lock(void) {
	if(capability_lock_depth++ != 0) return;
	cap_race_gate_t *race = active_cap_race;
	if(race && cap_race_actor != CAP_RACE_NONE && !cap_race_admitted)
		cap_race_wait_for_turn(race);
	while(atomic_flag_test_and_set_explicit(&capability_mutex,
		memory_order_acquire)) {}
}

void capability_host_unlock(void) {
	if(--capability_lock_depth != 0) return;
	cap_race_gate_t *race = active_cap_race;
	cap_race_actor_t actor = cap_race_actor;
	atomic_flag_clear_explicit(&capability_mutex, memory_order_release);
	if(race && actor != CAP_RACE_NONE) cap_race_complete_turn(race);
}

void *capability_host_allocate(size_t size) {
	if(capability_allocations >= capability_allocation_fail_after) return NULL;
	void *allocation = malloc(size);
	if(allocation) capability_allocations++;
	return allocation;
}

void capability_host_free(void *allocation) {
	if(!allocation) return;
	capability_frees++;
	free(allocation);
}

static void test_slice_release(kobject_t *base) {
	test_slice_t *slice = container_of(base, test_slice_t, object);
	slice->releases++;
	slice->release_outside_lock = capability_lock_depth == 0;
}

static void test_slice_init(test_slice_t *slice) {
	memset(slice, 0, sizeof(*slice));
	kobject_init(&slice->object, KOBJECT_TYPE_MEMORY_SLICE, test_slice_release);
}

static void publish_flag(void *context) {
	*(bool *)context = true;
}

static void escrow_abort_put(cap_escrow_t **escrow) {
	cap_escrow_cleanup_t cleanup = {0};
	cap_escrow_abort(*escrow, &cleanup);
	cap_escrow_cleanup_finish(&cleanup);
	cap_escrow_put(*escrow);
	*escrow = NULL;
}

static void escrow_discard_put(cap_escrow_t **escrow) {
	cap_escrow_cleanup_t cleanup = {0};
	cap_escrow_discard(*escrow, &cleanup);
	cap_escrow_cleanup_finish(&cleanup);
	cap_escrow_put(*escrow);
	*escrow = NULL;
}

static int escrow_publish(cap_escrow_t *escrow,
		capability_batch_publish_t publish, void *context) {
	cap_escrow_cleanup_t cleanup = {0};
	int ret = cap_escrow_publish(escrow, publish, context, &cleanup);
	cap_escrow_cleanup_finish(&cleanup);
	return ret;
}

static int escrow_abort_receive(cap_escrow_t *escrow,
		cap_escrow_receive_cookie_t cookie) {
	cap_escrow_cleanup_t cleanup = {0};
	int ret = cap_escrow_abort_receive(escrow, cookie, &cleanup);
	cap_escrow_cleanup_finish(&cleanup);
	return ret;
}

static int escrow_install(cap_escrow_t *escrow,
		cap_escrow_receive_cookie_t cookie, capability_precommit_t precommit,
		void *precommit_context, capability_batch_publish_t postcommit,
		void *postcommit_context) {
	cap_escrow_cleanup_t cleanup = {0};
	int ret = cap_escrow_install_receive(escrow, cookie, precommit,
		precommit_context, postcommit, postcommit_context, &cleanup);
	cap_escrow_cleanup_finish(&cleanup);
	return ret;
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
	cap_escrow_t *escrow = NULL;
	TEST_CHECK(cap_escrow_prepare(&source, &copy, 1, &escrow) == 0);
	bool published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag,
		&published) == 0 && published);
	cap_escrow_receive_cookie_t cookie;
	cap_handle_t future[CAP_BATCH_MAX_ATTACHMENTS];
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &target, &cookie,
		future) == 0 && target.occupied == 1
		&& batch_account_usage(&target_account.account) == 1);

	/* Model target process teardown while IPC receive owns RESERVED slots. */
	capability_table_destroy(&target);
	TEST_CHECK(cap_escrow_validate_receive(escrow, cookie) == -ESTALE
		&& target.occupied == 0
		&& batch_account_usage(&target_account.account) == 0);
	escrow_discard_put(&escrow);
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
	cap_escrow_t *escrow = NULL;
	TEST_CHECK(cap_escrow_prepare(&source, &move, 1, &escrow) == 0);
	capability_table_stop_accepting(&source);
	bool published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag,
		&published) == -EOBJCLOSED && !published);
	TEST_CHECK(lookup_slice(&source, handle));
	escrow_abort_put(&escrow);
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
		phased_publication_postcommit, &stopped_record) == -EOBJCLOSED);
	TEST_CHECK(stopped_record.precommit_calls == 0
		&& stopped_record.postcommit_calls == 0);
	capability_publication_abort(&stopped_publication, -EOBJCLOSED);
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

static capability_entry_t *batch_entry(capability_table_t *table,
		cap_handle_t handle) {
	uint32_t slot = cap_handle_slot(handle);
	capability_leaf_t *leaf = table->leaves[slot >> CAP_TABLE_LEAF_BITS];
	return leaf ? &leaf->entries[slot & (CAP_TABLE_LEAF_ENTRIES - 1)] : NULL;
}

static bool cap_escrow_prepare_allocation_test(uint64_t rights,
		uint32_t flags) {
	capability_table_t source;
	capability_table_init(&source, 8);
	test_slice_t slice;
	test_slice_init(&slice);
	cap_handle_t root;
	cap_handle_t first;
	cap_handle_t second;
	TEST_CHECK(capability_install(&source, &slice.object, rights, flags,
		&root) == 0);
	TEST_CHECK(capability_duplicate(&source, root, rights, flags, &first) == 0);
	TEST_CHECK(capability_duplicate(&source, root, rights, flags, &second) == 0);
	capability_batch_item_t items[] = {
		batch_item(first, CAP_BATCH_COPY),
		batch_item(second, CAP_BATCH_COPY),
	};
	for(size_t point = 0; point < 3; point++) {
		size_t baseline = capability_allocations - capability_frees;
		capability_allocation_fail_after = capability_allocations + point;
		cap_escrow_t *escrow = (cap_escrow_t *)(uintptr_t)1;
		TEST_CHECK(cap_escrow_prepare(&source, items, 2, &escrow) == -ENOMEM
			&& escrow == NULL);
		capability_allocation_fail_after = SIZE_MAX;
		TEST_CHECK(capability_allocations - capability_frees == baseline
			&& lookup_slice(&source, first) && lookup_slice(&source, second));
	}
	size_t baseline = capability_allocations - capability_frees;
	cap_escrow_t *escrow = NULL;
	TEST_CHECK(cap_escrow_prepare(&source, items, 2, &escrow) == 0);
	escrow_abort_put(&escrow);
	TEST_CHECK(capability_allocations - capability_frees == baseline);
	capability_table_destroy(&source);
	kobject_put(&slice.object);
	TEST_CHECK(slice.releases == 1);
	return true;
}

static bool cap_escrow_revoke_and_metadata_test(uint64_t rights,
		uint32_t flags) {
	capability_table_t source;
	capability_table_t target;
	capability_table_init(&source, 8);
	capability_table_init(&target, 8);
	test_slice_t first_slice;
	test_slice_t second_slice;
	test_slice_init(&first_slice);
	test_slice_init(&second_slice);
	cap_handle_t first;
	cap_handle_t second;
	TEST_CHECK(capability_install(&source, &first_slice.object, rights, flags,
		&first) == 0);
	TEST_CHECK(capability_install(&source, &second_slice.object, rights, flags,
		&second) == 0);

	capability_batch_item_t item = batch_item(first, CAP_BATCH_COPY);
	cap_escrow_t *escrow = NULL;
	TEST_CHECK(cap_escrow_prepare(&source, &item, 1, &escrow) == 0);
	TEST_CHECK(capability_revoke(&source, first) == 0);
	bool published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag, &published) != 0
		&& !published);
	escrow_abort_put(&escrow);

	item = batch_item(second, CAP_BATCH_COPY);
	TEST_CHECK(cap_escrow_prepare(&source, &item, 1, &escrow) == 0);
	published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag, &published) == 0
		&& published);
	cap_escrow_receive_cookie_t cookie;
	cap_handle_t future[CAP_BATCH_MAX_ATTACHMENTS] = {0};
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &target, &cookie, future) == 0);
	cap_escrow_receive_cookie_t duplicate_cookie = {0};
	cap_handle_t duplicate_handles[CAP_BATCH_MAX_ATTACHMENTS] = {0};
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &target, &duplicate_cookie,
		duplicate_handles) == -ESTALE);
	TEST_CHECK(duplicate_cookie.value == 0
		&& duplicate_handles[0] == CAP_HANDLE_INVALID && target.occupied == 1);
	TEST_CHECK(capability_revoke(&source, second) == 0);
	published = false;
	TEST_CHECK(escrow_install(escrow, cookie, NULL, NULL, publish_flag,
		&published) == -EKEYREVOKED && !published);
	TEST_CHECK(cap_escrow_validate_receive(escrow, cookie) == 0
		&& lookup_slice_error(&target, future[0]) == -EAGAIN);
	TEST_CHECK(escrow_abort_receive(escrow, cookie) == 0);
	escrow_discard_put(&escrow);

	cap_handle_t install_source;
	TEST_CHECK(capability_install(&source, &second_slice.object, rights, flags,
		&install_source) == 0);
	item = batch_item(install_source, CAP_BATCH_COPY);
	TEST_CHECK(cap_escrow_prepare(&source, &item, 1, &escrow) == 0);
	published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag, &published) == 0);
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &target, &cookie, future) == 0);
	TEST_CHECK(escrow_install(escrow, cookie, NULL, NULL, publish_flag,
		&published) == 0);
	capability_entry_t *entry = batch_entry(&target, future[0]);
	TEST_CHECK(entry && entry->state == CAP_SLOT_OCCUPIED
		&& entry->reserved_owner == NULL
		&& entry->reservation_kind == CAP_RESERVATION_NONE
		&& entry->reserved_index == 0 && !entry->reservation_charged);
	cap_escrow_put(escrow);
	capability_table_destroy(&source);
	capability_table_destroy(&target);
	kobject_put(&first_slice.object);
	kobject_put(&second_slice.object);
	TEST_CHECK(first_slice.releases == 1 && second_slice.releases == 1);
	return true;
}

typedef struct cap_race_worker {
	cap_race_actor_t actor;
	cap_race_gate_t *gate;
	cap_escrow_t *escrow;
	cap_escrow_receive_cookie_t cookie;
	capability_table_t *table;
	cap_handle_t handle;
	_Atomic uint32_t *postcommits;
	int result;
	bool cleanup_owned;
} cap_race_worker_t;

static void cap_race_postcommit(void *context) {
	atomic_fetch_add_explicit((_Atomic uint32_t *)context, 1,
		memory_order_relaxed);
}

static void *cap_race_worker_run(void *context) {
	cap_race_worker_t *worker = context;
	if(pthread_mutex_lock(&worker->gate->mutex) != 0) abort();
	while(!worker->gate->launched && !worker->gate->cancelled)
		if(pthread_cond_wait(&worker->gate->condition,
				&worker->gate->mutex) != 0) abort();
	bool cancelled = worker->gate->cancelled;
	if(pthread_mutex_unlock(&worker->gate->mutex) != 0) abort();
	if(cancelled) return NULL;
	cap_race_actor = worker->actor;
	cap_race_admitted = false;
	cap_escrow_cleanup_t cleanup = {0};
	switch(worker->actor) {
	case CAP_RACE_INSTALL:
		worker->result = cap_escrow_install_receive(worker->escrow,
			worker->cookie, NULL, NULL, cap_race_postcommit,
			worker->postcommits, &cleanup);
		break;
	case CAP_RACE_ABORT:
		worker->result = cap_escrow_abort_receive(worker->escrow,
			worker->cookie, &cleanup);
		break;
	case CAP_RACE_DISCARD:
		cap_escrow_discard(worker->escrow, &cleanup);
		worker->result = 0;
		break;
	case CAP_RACE_DESTROY:
		capability_table_destroy(worker->table);
		worker->result = 0;
		break;
	case CAP_RACE_REVOKE:
		worker->result = capability_revoke(worker->table, worker->handle);
		break;
	case CAP_RACE_NONE:
	default:
		abort();
	}
	worker->cleanup_owned = cleanup.owner != NULL;
	cap_escrow_cleanup_finish(&cleanup);
	return NULL;
}

static bool cap_race_run(const cap_race_actor_t *order, size_t count,
		cap_race_worker_t *workers) {
	cap_race_gate_t race = {
		.order = order,
		.count = count,
	};
	TEST_CHECK(pthread_mutex_init(&race.mutex, NULL) == 0);
	TEST_CHECK(pthread_cond_init(&race.condition, NULL) == 0);
	TEST_CHECK(active_cap_race == NULL);
	active_cap_race = &race;
	pthread_t threads[4];
	TEST_CHECK(count <= TEST_ARRAY_SIZE(threads));
	size_t created = 0;
	for(; created < count; created++) {
		workers[created].gate = &race;
		if(pthread_create(&threads[created], NULL, cap_race_worker_run,
				&workers[created]) != 0) break;
	}
	if(created != count) {
		if(pthread_mutex_lock(&race.mutex) != 0) abort();
		race.cancelled = true;
		if(pthread_cond_broadcast(&race.condition) != 0) abort();
		if(pthread_mutex_unlock(&race.mutex) != 0) abort();
		for(size_t i = 0; i < created; i++)
			if(pthread_join(threads[i], NULL) != 0) abort();
		active_cap_race = NULL;
		if(pthread_cond_destroy(&race.condition) != 0) abort();
		if(pthread_mutex_destroy(&race.mutex) != 0) abort();
		return false;
	}
	if(pthread_mutex_lock(&race.mutex) != 0) abort();
	race.launched = true;
	if(pthread_cond_broadcast(&race.condition) != 0) abort();
	if(pthread_mutex_unlock(&race.mutex) != 0) abort();
	for(size_t i = 0; i < count; i++)
		TEST_CHECK(pthread_join(threads[i], NULL) == 0);
	active_cap_race = NULL;
	TEST_CHECK(race.arrived == count && race.turn == count);
	TEST_CHECK(pthread_cond_destroy(&race.condition) == 0);
	TEST_CHECK(pthread_mutex_destroy(&race.mutex) == 0);
	return true;
}

static bool cap_escrow_terminal_race_test(uint64_t rights, uint32_t flags) {
	static const cap_race_actor_t orders[][4] = {
		{CAP_RACE_INSTALL, CAP_RACE_ABORT, CAP_RACE_DISCARD, CAP_RACE_DESTROY},
		{CAP_RACE_ABORT, CAP_RACE_INSTALL, CAP_RACE_DISCARD, CAP_RACE_DESTROY},
		{CAP_RACE_DISCARD, CAP_RACE_INSTALL, CAP_RACE_ABORT, CAP_RACE_DESTROY},
		{CAP_RACE_DESTROY, CAP_RACE_INSTALL, CAP_RACE_ABORT, CAP_RACE_DISCARD},
	};
	for(size_t iteration = 0; iteration < TEST_ARRAY_SIZE(orders); iteration++) {
		size_t allocation_baseline = capability_allocations - capability_frees;
		capability_table_t source;
		capability_table_t target;
		capability_table_init(&source, 4);
		capability_table_init(&target, 4);
		test_slice_t slice;
		test_slice_init(&slice);
		cap_handle_t handle;
		TEST_CHECK(capability_install(&source, &slice.object, rights, flags,
			&handle) == 0);
		capability_batch_item_t item = batch_item(handle, CAP_BATCH_MOVE);
		cap_escrow_t *escrow = NULL;
		TEST_CHECK(cap_escrow_prepare(&source, &item, 1, &escrow) == 0);
		bool published = false;
		TEST_CHECK(escrow_publish(escrow, publish_flag, &published) == 0
			&& published);
		kobject_put(&slice.object);
		cap_escrow_receive_cookie_t cookie;
		cap_handle_t future[CAP_BATCH_MAX_ATTACHMENTS];
		TEST_CHECK(cap_escrow_reserve_receive(escrow, &target, &cookie,
			future) == 0);
		_Atomic uint32_t postcommits = 0;
		cap_race_worker_t workers[] = {
			{.actor = CAP_RACE_INSTALL, .escrow = escrow, .cookie = cookie,
				.postcommits = &postcommits, .result = -1},
			{.actor = CAP_RACE_ABORT, .escrow = escrow, .cookie = cookie,
				.result = -1},
			{.actor = CAP_RACE_DISCARD, .escrow = escrow, .result = -1},
			{.actor = CAP_RACE_DESTROY, .table = &target, .result = -1},
		};
		TEST_CHECK(cap_race_run(orders[iteration], TEST_ARRAY_SIZE(workers),
			workers));
		bool install_won = orders[iteration][0] == CAP_RACE_INSTALL;
		bool abort_won = orders[iteration][0] == CAP_RACE_ABORT;
		TEST_CHECK(workers[0].result == (install_won ? 0 : -ESTALE));
		TEST_CHECK(workers[1].result == (abort_won ? 0 : -ESTALE));
		TEST_CHECK(atomic_load_explicit(&postcommits, memory_order_relaxed)
			== (install_won ? 1u : 0u));
		TEST_CHECK(workers[0].cleanup_owned == install_won);
		TEST_CHECK(workers[1].cleanup_owned == abort_won);
		TEST_CHECK(!install_won || !workers[2].cleanup_owned);
		TEST_CHECK(target.occupied == 0
			&& cap_escrow_validate_receive(escrow, cookie) == -ESTALE);
		cap_escrow_put(escrow);
		capability_table_destroy(&source);
		TEST_CHECK(slice.releases == 1 && slice.release_outside_lock);
		TEST_CHECK(capability_allocations - capability_frees
			== allocation_baseline);
	}
	return true;
}

static bool cap_escrow_revoke_install_race_test(uint64_t rights,
		uint32_t flags) {
	static const cap_race_actor_t orders[][2] = {
		{CAP_RACE_REVOKE, CAP_RACE_INSTALL},
		{CAP_RACE_INSTALL, CAP_RACE_REVOKE},
	};
	for(size_t iteration = 0; iteration < TEST_ARRAY_SIZE(orders); iteration++) {
		size_t allocation_baseline = capability_allocations - capability_frees;
		capability_table_t source;
		capability_table_t target;
		capability_table_init(&source, 4);
		capability_table_init(&target, 4);
		test_slice_t slice;
		test_slice_init(&slice);
		cap_handle_t root;
		cap_handle_t child;
		TEST_CHECK(capability_install(&source, &slice.object, rights, flags,
			&root) == 0);
		TEST_CHECK(capability_duplicate(&source, root, rights, flags, &child) == 0);
		capability_batch_item_t item = batch_item(child, CAP_BATCH_MOVE);
		cap_escrow_t *escrow = NULL;
		TEST_CHECK(cap_escrow_prepare(&source, &item, 1, &escrow) == 0);
		bool published = false;
		TEST_CHECK(escrow_publish(escrow, publish_flag, &published) == 0
			&& published);
		kobject_put(&slice.object);
		cap_escrow_receive_cookie_t cookie;
		cap_handle_t future[CAP_BATCH_MAX_ATTACHMENTS];
		TEST_CHECK(cap_escrow_reserve_receive(escrow, &target, &cookie,
			future) == 0);
		_Atomic uint32_t postcommits = 0;
		cap_race_worker_t workers[] = {
			{.actor = CAP_RACE_INSTALL, .escrow = escrow, .cookie = cookie,
				.postcommits = &postcommits, .result = -1},
			{.actor = CAP_RACE_REVOKE, .table = &source, .handle = root,
				.result = -1},
		};
		TEST_CHECK(cap_race_run(orders[iteration], TEST_ARRAY_SIZE(workers),
			workers));
		bool revoke_won = orders[iteration][0] == CAP_RACE_REVOKE;
		TEST_CHECK(workers[1].result == 0);
		TEST_CHECK(workers[0].result == (revoke_won ? -EKEYREVOKED : 0));
		TEST_CHECK(atomic_load_explicit(&postcommits, memory_order_relaxed)
			== (revoke_won ? 0u : 1u));
		if(revoke_won) {
			TEST_CHECK(cap_escrow_validate_receive(escrow, cookie) == 0);
			TEST_CHECK(escrow_abort_receive(escrow, cookie) == 0);
			escrow_discard_put(&escrow);
		} else {
			TEST_CHECK(lookup_slice_error(&target, future[0]) == -EKEYREVOKED);
			cap_escrow_put(escrow);
			escrow = NULL;
		}
		capability_table_destroy(&source);
		capability_table_destroy(&target);
		TEST_CHECK(slice.releases == 1 && slice.release_outside_lock);
		TEST_CHECK(capability_allocations - capability_frees
			== allocation_baseline);
	}
	return true;
}

typedef struct destroy_discard_race {
	pthread_mutex_t mutex;
	pthread_cond_t condition;
	cap_escrow_t *escrow;
	bool interleave_called;
	bool interleave_outside_lock;
	bool discard_done;
	bool discard_cleanup_empty;
} destroy_discard_race_t;

static destroy_discard_race_t *active_destroy_discard_race;

static void destroy_discard_interleave(cap_escrow_t *escrow) {
	destroy_discard_race_t *race = active_destroy_discard_race;
	if(!race || race->escrow != escrow) abort();
	if(pthread_mutex_lock(&race->mutex) != 0) abort();
	race->interleave_called = true;
	race->interleave_outside_lock = capability_lock_depth == 0;
	if(pthread_cond_broadcast(&race->condition) != 0) abort();
	while(!race->discard_done)
		if(pthread_cond_wait(&race->condition, &race->mutex) != 0) abort();
	if(pthread_mutex_unlock(&race->mutex) != 0) abort();
}

static void *destroy_discard_worker(void *context) {
	destroy_discard_race_t *race = context;
	if(pthread_mutex_lock(&race->mutex) != 0) abort();
	while(!race->interleave_called)
		if(pthread_cond_wait(&race->condition, &race->mutex) != 0) abort();
	if(pthread_mutex_unlock(&race->mutex) != 0) abort();
	cap_escrow_cleanup_t cleanup = {0};
	cap_escrow_discard(race->escrow, &cleanup);
	race->discard_cleanup_empty = cleanup.owner == NULL;
	cap_escrow_cleanup_finish(&cleanup);
	if(pthread_mutex_lock(&race->mutex) != 0) abort();
	race->discard_done = true;
	if(pthread_cond_broadcast(&race->condition) != 0) abort();
	if(pthread_mutex_unlock(&race->mutex) != 0) abort();
	return NULL;
}

static bool cap_escrow_destroy_discard_merge_test(uint64_t rights,
		uint32_t flags, capability_test_backend_t *backend) {
	size_t allocation_baseline = capability_allocations - capability_frees;
	const uint64_t quota[] = {1};
	batch_account_t root = {0};
	batch_account_t source_account = {0};
	batch_account_t target_account = {0};
	TEST_CHECK(resource_account_init(&root.account, quota, 1,
		batch_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&source_account.account,
		&root.account, quota, 1, batch_account_release) == 0);
	TEST_CHECK(resource_account_init_child(&target_account.account,
		&root.account, quota, 1, batch_account_release) == 0);
	capability_table_t source;
	capability_table_t target;
	capability_table_init(&source, 4);
	capability_table_init(&target, 4);
	capability_table_bind_resource_account(&source, &source_account.account, 0);
	capability_table_bind_resource_account(&target, &target_account.account, 0);
	test_slice_t slice;
	test_slice_init(&slice);
	cap_handle_t handle;
	TEST_CHECK(capability_install(&source, &slice.object, rights, flags,
		&handle) == 0);
	capability_batch_item_t item = batch_item(handle, CAP_BATCH_MOVE);
	cap_escrow_t *escrow = NULL;
	TEST_CHECK(cap_escrow_prepare(&source, &item, 1, &escrow) == 0);
	bool published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag, &published) == 0
		&& published);
	kobject_put(&slice.object);
	TEST_CHECK(batch_account_usage(&root.account) == 1
		&& batch_account_usage(&source_account.account) == 1
		&& batch_account_usage(&target_account.account) == 0);
	cap_escrow_receive_cookie_t cookie;
	cap_handle_t future[CAP_BATCH_MAX_ATTACHMENTS];
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &target, &cookie, future) == 0);
	TEST_CHECK(batch_account_usage(&root.account) == 1
		&& batch_account_usage(&source_account.account) == 1
		&& batch_account_usage(&target_account.account) == 1);
	/* The prepared ticket and MOVE provenance now own every account reference
	 * needed by terminal cleanup; the test tables no longer borrow them. */
	source.resource_account = NULL;
	target.resource_account = NULL;
	resource_account_release(&source_account.account);
	resource_account_release(&target_account.account);
	resource_account_release(&root.account);
	destroy_discard_race_t race = {.escrow = escrow};
	TEST_CHECK(pthread_mutex_init(&race.mutex, NULL) == 0);
	TEST_CHECK(pthread_cond_init(&race.condition, NULL) == 0);
	active_destroy_discard_race = &race;
	backend->escrow_cleanup_interleave = destroy_discard_interleave;
	capability_set_test_backend(backend);
	pthread_t discard_thread;
	TEST_CHECK(pthread_create(&discard_thread, NULL, destroy_discard_worker,
		&race) == 0);
	capability_table_destroy(&target);
	TEST_CHECK(pthread_join(discard_thread, NULL) == 0);
	backend->escrow_cleanup_interleave = NULL;
	capability_set_test_backend(backend);
	active_destroy_discard_race = NULL;
	TEST_CHECK(pthread_cond_destroy(&race.condition) == 0);
	TEST_CHECK(pthread_mutex_destroy(&race.mutex) == 0);
	TEST_CHECK(race.interleave_called && race.interleave_outside_lock
		&& race.discard_cleanup_empty
		&& cap_escrow_validate_receive(escrow, cookie) == -ESTALE);
	cap_escrow_put(escrow);
	capability_table_destroy(&source);
	TEST_CHECK(slice.releases == 1 && slice.release_outside_lock);
	TEST_CHECK(root.released && root.release_outside_lock
		&& source_account.released && source_account.release_outside_lock
		&& target_account.released && target_account.release_outside_lock);
	TEST_CHECK(root.usage_at_release == 0 && root.reservations_at_release == 0
		&& source_account.usage_at_release == 0
		&& source_account.reservations_at_release == 0
		&& target_account.usage_at_release == 0
		&& target_account.reservations_at_release == 0);
	TEST_CHECK(capability_allocations - capability_frees == allocation_baseline);
	return true;
}

bool capability_batch_test(void) {
	capability_test_backend_t backend = {
		.allocate = capability_host_allocate,
		.free = capability_host_free,
		.lock = capability_host_lock,
		.unlock = capability_host_unlock,
	};
	capability_set_test_backend(&backend);
	size_t allocation_baseline = capability_allocations - capability_frees;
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
	TEST_CHECK(cap_escrow_prepare_allocation_test(source_rights, source_flags));
	TEST_CHECK(cap_escrow_revoke_and_metadata_test(source_rights, source_flags));
	TEST_CHECK(cap_escrow_terminal_race_test(source_rights, source_flags));
	TEST_CHECK(cap_escrow_revoke_install_race_test(source_rights, source_flags));
	TEST_CHECK(cap_escrow_destroy_discard_merge_test(source_rights, source_flags,
		&backend));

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
	cap_escrow_t *accounted_escrow = NULL;
	TEST_CHECK(cap_escrow_prepare(&accounted_source, &accounted_move, 1,
		&accounted_escrow) == 0);
	bool accounted_published = false;
	TEST_CHECK(escrow_publish(accounted_escrow, publish_flag,
		&accounted_published) == 0 && accounted_published);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 1);
	cap_escrow_receive_cookie_t accounted_cookie;
	cap_handle_t accounted_future[CAP_BATCH_MAX_ATTACHMENTS];
	TEST_CHECK(cap_escrow_reserve_receive(accounted_escrow,
		&accounted_target, &accounted_cookie, accounted_future) == 0);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 1
		&& batch_account_usage(&cap_target.account) == 1);
	uint32_t rejected_precommits = 0;
	accounted_published = false;
	TEST_CHECK(escrow_install(accounted_escrow, accounted_cookie,
		reject_precommit, &rejected_precommits, publish_flag,
		&accounted_published) == -EAGAIN);
	TEST_CHECK(rejected_precommits == 1 && !accounted_published
		&& cap_escrow_validate_receive(accounted_escrow, accounted_cookie) == 0);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 1
		&& batch_account_usage(&cap_target.account) == 1);
	TEST_CHECK(escrow_abort_receive(accounted_escrow, accounted_cookie) == 0);
	TEST_CHECK(batch_account_usage(&cap_root.account) == 1
		&& batch_account_usage(&cap_source.account) == 1
		&& batch_account_usage(&cap_target.account) == 0);
	cap_escrow_receive_cookie_t old_cookie = accounted_cookie;
	TEST_CHECK(cap_escrow_reserve_receive(accounted_escrow,
		&accounted_target, &accounted_cookie, accounted_future) == 0);
	TEST_CHECK(accounted_cookie.value != old_cookie.value
		&& escrow_abort_receive(accounted_escrow, old_cookie) == -ESTALE);
	accounted_published = false;
	TEST_CHECK(escrow_install(accounted_escrow, accounted_cookie, NULL, NULL,
		publish_flag, &accounted_published) == 0 && accounted_published);
	cap_escrow_put(accounted_escrow);
	accounted_escrow = NULL;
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
	cap_escrow_t *escrow = NULL;
	TEST_CHECK(cap_escrow_prepare(&source, two_moves, 2, &escrow) == 0);
	TEST_CHECK(capability_close(&source, second_handle) == 0);
	bool published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag,
		&published) != 0);
	TEST_CHECK(!published);
	TEST_CHECK(lookup_slice(&source, first_handle));
	escrow_abort_put(&escrow);

	/* Prepare/abort is a MOVE rollback and leaves the source visible. */
	capability_batch_item_t move = batch_item(first_handle, CAP_BATCH_MOVE);
	TEST_CHECK(cap_escrow_prepare(&source, &move, 1, &escrow) == 0);
	escrow_abort_put(&escrow);
	TEST_CHECK(lookup_slice(&source, first_handle));

	/* Duplicate handles, nodes, and ancestor/descendant pairs are rejected. */
	capability_batch_item_t duplicate[] = {move, move};
	TEST_CHECK(cap_escrow_prepare(&source, duplicate, 2, &escrow)
		== -EINVAL);
	cap_handle_t child_handle;
	TEST_CHECK(capability_duplicate(&source, first_handle, source_rights,
		source_flags, &child_handle) == 0);
	capability_batch_item_t overlap[] = {
		batch_item(first_handle, CAP_BATCH_COPY),
		batch_item(child_handle, CAP_BATCH_COPY),
	};
	TEST_CHECK(cap_escrow_prepare(&source, overlap, 2, &escrow)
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
	TEST_CHECK(cap_escrow_prepare(&source, copies, 2, &escrow) == 0);
	published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag,
		&published) == 0);
	TEST_CHECK(published);
	capability_table_t tiny_target;
	capability_table_init(&tiny_target, 1);
	cap_escrow_receive_cookie_t cookie;
	cap_handle_t future[CAP_BATCH_MAX_ATTACHMENTS] = {0};
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &tiny_target,
		&cookie, future) == -EDQUOT);
	TEST_CHECK(tiny_target.occupied == 0);
	escrow_discard_put(&escrow);
	capability_table_destroy(&tiny_target);

	/* Exhausted physical slots fail independently of quota accounting. */
	TEST_CHECK(cap_escrow_prepare(&source, &copies[0], 1, &escrow) == 0);
	published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag,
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
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &full_target,
		&cookie, future) == -ENOSPC);
	TEST_CHECK(full_target.occupied == 0);
	escrow_discard_put(&escrow);
	capability_table_destroy(&full_target);

	/* Future handles are unlookupable until all escrow nodes commit together. */
	move = batch_item(first_handle, CAP_BATCH_MOVE);
	TEST_CHECK(cap_escrow_prepare(&source, &move, 1, &escrow) == 0);
	published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag,
		&published) == 0 && published);
	TEST_CHECK(!lookup_slice(&source, first_handle));
	capability_table_t target;
	capability_table_init(&target, 8);
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &target,
		&cookie, future) == 0);
	kobject_t *object = NULL;
	TEST_CHECK(capability_lookup(&target, future[0], KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, &object) == -EAGAIN);
	capability_table_stop_accepting(&target);
	published = false;
	TEST_CHECK(escrow_install(escrow, cookie, NULL, NULL, publish_flag,
		&published) == -EOBJCLOSED && !published);
	TEST_CHECK(capability_lookup(&target, future[0], KOBJECT_TYPE_MEMORY_SLICE,
		CAP_RIGHT_MEMORY_MAP, &object) == -EAGAIN);
	TEST_CHECK(escrow_abort_receive(escrow, cookie) == 0);
	escrow_discard_put(&escrow);
	capability_table_destroy(&target);

	/* A fresh accepting target can still atomically install escrow. */
	move = batch_item(child_handle, CAP_BATCH_MOVE);
	TEST_CHECK(cap_escrow_prepare(&source, &move, 1, &escrow) == 0);
	published = false;
	TEST_CHECK(escrow_publish(escrow, publish_flag,
		&published) == 0 && published);
	capability_table_init(&target, 8);
	TEST_CHECK(cap_escrow_reserve_receive(escrow, &target,
		&cookie, future) == 0);
	published = false;
	TEST_CHECK(escrow_install(escrow, cookie, NULL, NULL, publish_flag,
		&published) == 0 && published);
	cap_escrow_put(escrow);
	escrow = NULL;
	TEST_CHECK(lookup_slice(&target, future[0]));

	capability_table_destroy(&source);
	capability_table_destroy(&target);
	kobject_put(&first.object);
	kobject_put(&second.object);
	TEST_CHECK(first.releases == 1);
	TEST_CHECK(second.releases == 1);
	TEST_CHECK(capability_allocations - capability_frees == allocation_baseline);
	capability_set_test_backend(NULL);
	return true;
}
