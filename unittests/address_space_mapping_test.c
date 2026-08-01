#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <asm/prctl.h>
#include <unistd.h>

#include <kernel/address_space_mapping.h>
#include <kernel/cpu.h>
#include <kernel/process.h>

#include "test.h"

extern long syscall(long number, ...);

typedef struct mapping_test_entry {
	address_space_mapping_t common;
	volatile uint32_t references;
	uint32_t unmap_calls;
} mapping_test_entry_t;

typedef struct mapping_test_race {
	address_space_t address_space;
	mapping_test_entry_t *mapping;
	pthread_mutex_t mutex;
	pthread_cond_t condition;
	bool active_pinned;
	bool competitor_done;
	bool quiescent_competitor;
	int active_result;
	int competitor_result;
	cpu_t main_cpu;
	cpu_t active_cpu;
	cpu_t competitor_cpu;
} mapping_test_race_t;

static size_t mapping_test_live_allocations;

static void mapping_test_set_cpu(cpu_t *cpu) {
	memset(cpu, 0, sizeof(*cpu));
	cpu->self = cpu;
	if(syscall(SYS_arch_prctl, ARCH_SET_GS, cpu) != 0) abort();
}

static bool mapping_test_retain(address_space_mapping_t *common) {
	mapping_test_entry_t *mapping = container_of(common, mapping_test_entry_t,
		common);
	uint32_t references = atomic_load(&mapping->references, ATOMIC_RELAXED);
	while(references != 0) {
		if(atomic_compare_exchange_weak(&mapping->references, &references,
				references + 1, ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			return true;
	}
	return false;
}

static void mapping_test_release(address_space_mapping_t *common) {
	mapping_test_entry_t *mapping = container_of(common, mapping_test_entry_t,
		common);
	if(atomic_sub_fetch(&mapping->references, 1, ATOMIC_ACQ_REL) != 0) return;
	mapping_test_live_allocations--;
	free(mapping);
}

static int mapping_test_unmap(address_space_mapping_t *common,
		address_space_mapping_unmap_mode_t mode) {
	mapping_test_entry_t *mapping = container_of(common, mapping_test_entry_t,
		common);
	mapping_test_race_t *race = container_of(common->address_space,
		mapping_test_race_t, address_space);
	if(mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE) {
		if(pthread_mutex_lock(&race->mutex) != 0) abort();
		race->active_pinned = true;
		if(pthread_cond_broadcast(&race->condition) != 0) abort();
		while(!race->competitor_done)
			if(pthread_cond_wait(&race->condition, &race->mutex) != 0) abort();
		if(pthread_mutex_unlock(&race->mutex) != 0) abort();
	}

	irq_flags_t flags = ranked_spinlock_acquire(
		&common->address_space->page_table_lock);
	if(common->address_space_node.next == &common->address_space_node) {
		ranked_spinlock_release(&common->address_space->page_table_lock, flags);
		return ADDRESS_SPACE_MAPPING_UNMAP_STALE;
	}
	mapping->unmap_calls++;
	address_space_mapping_remove_locked(common);
	ranked_spinlock_release(&common->address_space->page_table_lock, flags);
	return ADDRESS_SPACE_MAPPING_UNMAP_REMOVED;
}

static void *mapping_test_active_worker(void *opaque) {
	mapping_test_race_t *race = opaque;
	mapping_test_set_cpu(&race->active_cpu);
	race->active_result = address_space_unmap_first(&race->address_space);
	return NULL;
}

static void *mapping_test_competitor_worker(void *opaque) {
	mapping_test_race_t *race = opaque;
	mapping_test_set_cpu(&race->competitor_cpu);
	if(pthread_mutex_lock(&race->mutex) != 0) abort();
	while(!race->active_pinned)
		if(pthread_cond_wait(&race->condition, &race->mutex) != 0) abort();
	if(pthread_mutex_unlock(&race->mutex) != 0) abort();

	if(race->quiescent_competitor) {
		atomic_store(&race->address_space.state, ADDRESS_SPACE_QUIESCENT,
			ATOMIC_RELEASE);
		race->competitor_result = address_space_unmap_first_quiescent(
			&race->address_space);
	} else {
		if(!mapping_test_retain(&race->mapping->common)) abort();
		irq_flags_t flags = ranked_spinlock_acquire(
			&race->address_space.page_table_lock);
		race->mapping->unmap_calls++;
		address_space_mapping_remove_locked(&race->mapping->common);
		ranked_spinlock_release(&race->address_space.page_table_lock, flags);
		mapping_test_release(&race->mapping->common);
		race->competitor_result = ADDRESS_SPACE_MAPPING_UNMAP_REMOVED;
	}

	if(pthread_mutex_lock(&race->mutex) != 0) abort();
	race->competitor_done = true;
	if(pthread_cond_broadcast(&race->condition) != 0) abort();
	if(pthread_mutex_unlock(&race->mutex) != 0) abort();
	return NULL;
}

static bool mapping_test_race(bool quiescent_competitor) {
	size_t allocation_baseline = mapping_test_live_allocations;
	mapping_test_race_t race;
	memset(&race, 0, sizeof(race));
	mapping_test_set_cpu(&race.main_cpu);
	ranked_spinlock_init(&race.address_space.page_table_lock,
		LOCK_RANK_ADDRESS_SPACE, "test.mapping.page_table");
	list_init(&race.address_space.mappings);
	atomic_store(&race.address_space.state, ADDRESS_SPACE_ACTIVE, ATOMIC_RELAXED);
	TEST_CHECK(pthread_mutex_init(&race.mutex, NULL) == 0);
	TEST_CHECK(pthread_cond_init(&race.condition, NULL) == 0);
	race.quiescent_competitor = quiescent_competitor;
	race.mapping = calloc(1, sizeof(*race.mapping));
	TEST_CHECK(race.mapping != NULL);
	mapping_test_live_allocations++;
	atomic_store(&race.mapping->references, 1, ATOMIC_RELAXED);
	address_space_mapping_init(&race.mapping->common, &race.address_space,
		mapping_test_retain, mapping_test_release, mapping_test_unmap);
	irq_flags_t flags = ranked_spinlock_acquire(&race.address_space.page_table_lock);
	address_space_mapping_publish_locked(&race.mapping->common);
	ranked_spinlock_release(&race.address_space.page_table_lock, flags);

	pthread_t active_thread;
	pthread_t competitor_thread;
	TEST_CHECK(pthread_create(&active_thread, NULL, mapping_test_active_worker,
		&race) == 0);
	TEST_CHECK(pthread_create(&competitor_thread, NULL,
		mapping_test_competitor_worker, &race) == 0);
	TEST_CHECK(pthread_join(active_thread, NULL) == 0);
	TEST_CHECK(pthread_join(competitor_thread, NULL) == 0);
	TEST_CHECK(race.active_result == -ENOENT);
	TEST_CHECK(race.competitor_result == ADDRESS_SPACE_MAPPING_UNMAP_REMOVED);
	TEST_CHECK(race.mapping->unmap_calls == 1);
	TEST_CHECK(atomic_load(&race.mapping->references, ATOMIC_RELAXED) == 1);
	TEST_CHECK(list_empty(&race.address_space.mappings));
	mapping_test_release(&race.mapping->common);
	TEST_CHECK(mapping_test_live_allocations == allocation_baseline);
	TEST_CHECK(pthread_cond_destroy(&race.condition) == 0);
	TEST_CHECK(pthread_mutex_destroy(&race.mutex) == 0);
	TEST_CHECK(syscall(SYS_arch_prctl, ARCH_SET_GS, 0) == 0);
	return true;
}

bool address_space_mapping_test(void) {
	TEST_CHECK(!address_space_user_range_allowed(USER_VADDR_MIN, 0));
	TEST_CHECK(!address_space_user_range_allowed(USER_VADDR_MIN - 1, 1));
	TEST_CHECK(address_space_user_range_allowed(USER_VADDR_MIN, 1));
	TEST_CHECK(address_space_user_range_allowed(USER_VADDR_MAX - 1, 1));
	TEST_CHECK(!address_space_user_range_allowed(USER_VADDR_MAX, 1));
	TEST_CHECK(!address_space_user_range_allowed(USER_VADDR_MAX - 1, 2));
	TEST_CHECK(!address_space_user_range_allowed(UINTPTR_MAX - 1, 4));
	/* active dispatcher vs address-space teardown */
	TEST_CHECK(mapping_test_race(true));
	/* active dispatcher vs an object-specific explicit unmap */
	TEST_CHECK(mapping_test_race(false));
	return true;
}
