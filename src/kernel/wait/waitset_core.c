#include <kernel/waitset_core.h>

#include <utils/atomic.h>
#include <utils/memutils.h>

struct waitset_core_wait {
	wait_operation_t operation;
	waitset_core_t *core;
	uint32_t source_count;
	volatile uint32_t ended;
	uint32_t scan_cursor;
	uint64_t scan_generation;
	void *owner;
	waitset_core_owner_release_t owner_release;
	void *context;
	waitset_core_context_release_t context_release;
	waitset_core_source_wait_t sources[];
};

static irq_flags_t core_lock(waitset_core_t *core) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&core->lock.raw);
	return 0;
#else
	return ranked_spinlock_acquire(&core->lock);
#endif
}

static void core_unlock(waitset_core_t *core, irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&core->lock.raw);
#else
	ranked_spinlock_release(&core->lock, flags);
#endif
}

static void source_detach(wait_operation_participant_t *participant) {
	waitset_core_source_wait_t *source_wait = container_of(participant,
		waitset_core_source_wait_t, participant);
	waitset_core_registration_t *registration = source_wait->registration;
	if(registration->ops->try_detach(registration->source, source_wait))
		(void)wait_operation_participant_settle(participant);
}

static void wait_release(wait_operation_t *operation) {
	waitset_core_wait_t *wait = container_of(operation, waitset_core_wait_t,
		operation);
	waitset_core_t *core = wait->core;
	irq_flags_t flags = core_lock(core);
	if(core->active_wait == wait) {
		core->active_wait = NULL;
		core->active = 0;
	}
	core_unlock(core, flags);
	if(wait->context_release) wait->context_release(wait->context);
	if(wait->owner_release) wait->owner_release(wait->owner);
}

int waitset_core_source_attach(wait_operation_t *operation,
		waitset_core_source_wait_t *source_wait) {
	if(!operation || !source_wait || !source_wait->registration) return -EINVAL;
	return wait_operation_participant_attach(operation,
		&source_wait->participant, source_detach);
}

int waitset_core_init(waitset_core_t *core,
		waitset_core_registration_t **slots, uint32_t capacity) {
	if(!core || !slots || capacity == 0) return -EINVAL;
	size_t slot_bytes;
	if(__builtin_mul_overflow((size_t)capacity, sizeof(*slots), &slot_bytes))
		return -EOVERFLOW;
	memset(core, 0, sizeof(*core));
	ranked_spinlock_init(&core->lock, LOCK_RANK_WAITSET_CORE, "waitset.core");
	memset(slots, 0, slot_bytes);
	core->slots = slots;
	core->capacity = capacity;
	return 0;
}

static bool registration_valid(const waitset_core_registration_t *registration) {
	return registration && registration->id != 0 && registration->source
		&& registration->ops && registration->ops->attach_and_arm
		&& registration->ops->try_detach && registration->ops->is_ready;
}

int waitset_core_add(waitset_core_t *core,
		waitset_core_registration_t *registration) {
	if(!core || !registration_valid(registration)) return -EINVAL;
	irq_flags_t flags = core_lock(core);
	if(core->active) {
		core_unlock(core, flags);
		return -EBUSY;
	}
	uint32_t free_slot = core->capacity;
	for(uint32_t i = 0; i < core->capacity; i++) {
		if(!core->slots[i]) {
			if(free_slot == core->capacity) free_slot = i;
			continue;
		}
		if(core->slots[i] == registration
				|| core->slots[i]->id == registration->id) {
			core_unlock(core, flags);
			return -EEXIST;
		}
	}
	if(free_slot == core->capacity) {
		core_unlock(core, flags);
		return -ENOSPC;
	}
	core->slots[free_slot] = registration;
	core->count++;
	core_unlock(core, flags);
	return 0;
}

int waitset_core_remove(waitset_core_t *core, uint64_t registration_id,
		waitset_core_registration_t **out_registration) {
	if(out_registration) *out_registration = NULL;
	if(!core || !out_registration || registration_id == 0) return -EINVAL;
	irq_flags_t flags = core_lock(core);
	if(core->active) {
		core_unlock(core, flags);
		return -EBUSY;
	}
	for(uint32_t i = 0; i < core->capacity; i++) {
		if(core->slots[i] && core->slots[i]->id == registration_id) {
			*out_registration = core->slots[i];
			core->slots[i] = NULL;
			core->count--;
			if(core->cursor >= core->capacity) core->cursor = 0;
			core_unlock(core, flags);
			return 0;
		}
	}
	core_unlock(core, flags);
	return -ENOENT;
}

int waitset_core_wait_begin(waitset_core_t *core, resource_account_t *account,
		waitset_core_wait_t **out_wait) {
	return waitset_core_wait_begin_owned(core, account, NULL, NULL, out_wait);
}

int waitset_core_wait_begin_owned(waitset_core_t *core,
		resource_account_t *account, void *owner,
		waitset_core_owner_release_t owner_release,
		waitset_core_wait_t **out_wait) {
	int ret = waitset_core_wait_prepare_owned(core, account, owner,
		owner_release, out_wait);
	if(ret != 0) return ret;
	return waitset_core_wait_arm(*out_wait);
}

int waitset_core_wait_prepare_owned(waitset_core_t *core,
		resource_account_t *account, void *owner,
		waitset_core_owner_release_t owner_release,
		waitset_core_wait_t **out_wait) {
	if(out_wait) *out_wait = NULL;
	if(!core || !account || !out_wait || (!!owner != !!owner_release))
		return -EINVAL;
	irq_flags_t flags = core_lock(core);
	if(core->active) {
		core_unlock(core, flags);
		return -EBUSY;
	}
	if(core->count == 0) {
		core_unlock(core, flags);
		return -EINVAL;
	}
	core->active = 1;
	uint32_t count = core->count;
	size_t source_bytes;
	size_t allocation_size;
	if(__builtin_mul_overflow((size_t)count,
			sizeof(waitset_core_source_wait_t), &source_bytes)
			|| __builtin_add_overflow(sizeof(waitset_core_wait_t), source_bytes,
				&allocation_size)) {
		core->active = 0;
		core_unlock(core, flags);
		return -EOVERFLOW;
	}
	core_unlock(core, flags);
	wait_operation_t *operation = NULL;
	int ret = wait_operation_create(account, allocation_size, wait_release,
		&operation);
	if(ret != 0) {
		flags = core_lock(core);
		core->active = 0;
		core_unlock(core, flags);
		return ret;
	}
	waitset_core_wait_t *wait = container_of(operation, waitset_core_wait_t,
		operation);
	wait->core = core;
	wait->source_count = count;
	wait->owner = owner;
	wait->owner_release = owner_release;
	flags = core_lock(core);
	core->active_wait = wait;
	uint32_t source_index = 0;
	for(uint32_t i = 0; i < core->capacity; i++) {
		if(!core->slots[i]) continue;
		wait->sources[source_index++].registration = core->slots[i];
	}
	core_unlock(core, flags);
	*out_wait = wait;
	return 0;
}

int waitset_core_wait_arm(waitset_core_wait_t *wait) {
	if(!wait) return -EINVAL;
	wait_operation_t *operation = &wait->operation;
	uint32_t count = wait->source_count;
	int ret = 0;
	for(uint32_t i = 0; i < count; i++) {
		waitset_core_source_wait_t *source_wait = &wait->sources[i];
		waitset_core_registration_t *registration = source_wait->registration;
		ret = registration->ops->attach_and_arm(registration->source,
			operation, source_wait);
		if(ret == 0) continue;
		if(ret == 1)
			(void)wait_operation_complete(operation, WAIT_RESULT_CONDITION, 0);
		else if(wait_operation_result(operation, NULL) == WAIT_RESULT_NONE)
			(void)wait_operation_complete(operation,
				(ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
					? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED, ret);
		break;
	}
	return 0;
}

wait_operation_t *waitset_core_active_operation_get(waitset_core_t *core) {
	if(!core) return NULL;
	irq_flags_t flags = core_lock(core);
	wait_operation_t *operation = core->active_wait
		? &core->active_wait->operation : NULL;
	if(operation && !wait_operation_get(operation)) operation = NULL;
	core_unlock(core, flags);
	return operation;
}

wait_operation_t *waitset_core_wait_operation(waitset_core_wait_t *wait) {
	return wait ? &wait->operation : NULL;
}

int waitset_core_wait_set_context(waitset_core_wait_t *wait, void *context,
		waitset_core_context_release_t release) {
	if(!wait || !context || !release || wait->context || wait->context_release)
		return -EINVAL;
	wait->context = context;
	wait->context_release = release;
	return 0;
}

static bool wait_sources_settled(const waitset_core_wait_t *wait) {
	for(uint32_t i = 0; i < wait->source_count; i++)
		if(atomic_load(&wait->sources[i].participant.attached,
				ATOMIC_ACQUIRE) != 0)
			return false;
	return true;
}

bool waitset_core_wait_drain_sources(waitset_core_wait_t *wait) {
	if(!wait) return true;
	for(uint32_t i = 0; i < wait->source_count; i++) {
		wait_operation_participant_t *participant
			= &wait->sources[i].participant;
		if(atomic_load(&participant->attached, ATOMIC_ACQUIRE) != 0
				&& participant->detach)
			participant->detach(participant);
	}
	return wait_sources_settled(wait);
}

int waitset_core_wait_scan(waitset_core_wait_t *wait,
		waitset_core_record_t *records, uint32_t capacity,
		waitset_core_scan_t *out_scan) {
	if(!wait || !out_scan || (capacity != 0 && !records)) return -EINVAL;
	memset(out_scan, 0, sizeof(*out_scan));
	if(wait_operation_result(&wait->operation, NULL) == WAIT_RESULT_NONE)
		return -EAGAIN;
	waitset_core_t *core = wait->core;
	irq_flags_t flags = core_lock(core);
	uint32_t emitted = 0;
	uint32_t last = core->cursor;
	bool more = false;
	uint32_t index = core->cursor;
	for(uint32_t offset = 0; offset < core->capacity; offset++) {
		waitset_core_registration_t *registration = core->slots[index];
		if(registration && registration->ops->is_ready(registration->source)) {
			if(emitted < capacity) {
				records[emitted++].registration_id = registration->id;
				last = index + 1 == core->capacity ? 0 : index + 1;
			} else {
				more = true;
				break;
			}
		}
		if(++index == core->capacity) index = 0;
	}
	wait->scan_cursor = emitted ? last : core->cursor;
	wait->scan_generation++;
	if(wait->scan_generation == 0) wait->scan_generation++;
	out_scan->wait = wait;
	out_scan->record_count = emitted;
	out_scan->more = more;
	out_scan->valid = true;
	out_scan->generation = wait->scan_generation;
	core_unlock(core, flags);
	return 0;
}

static int wait_end(waitset_core_wait_t *wait,
		const waitset_core_scan_t *committed_scan, bool release_creator) {
	if(!wait) return -EINVAL;
	if(committed_scan && (!committed_scan->valid
			|| committed_scan->wait != wait
			|| committed_scan->generation != wait->scan_generation))
		return -EINVAL;
	uint32_t expected = 0;
	if(!atomic_compare_exchange_strong(&wait->ended, &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		return -EALREADY;
	waitset_core_t *core = wait->core;
	irq_flags_t flags = core_lock(core);
	if(core->active_wait != wait) {
		core_unlock(core, flags);
		atomic_store(&wait->ended, 0, ATOMIC_RELEASE);
		return -ESTALE;
	}
	if(committed_scan) core->cursor = wait->scan_cursor;
	if(wait_sources_settled(wait)) {
		core->active_wait = NULL;
		core->active = 0;
	}
	core_unlock(core, flags);
	/* Participant references keep the wait and immutable registrations alive.
	 * wait_release clears active_wait after the final callback settles. */
	if(release_creator) wait_operation_put(&wait->operation);
	return 0;
}

int waitset_core_wait_end(waitset_core_wait_t *wait,
		const waitset_core_scan_t *committed_scan) {
	return wait_end(wait, committed_scan, true);
}

int waitset_core_wait_end_retained(waitset_core_wait_t *wait,
		const waitset_core_scan_t *committed_scan) {
	return wait_end(wait, committed_scan, false);
}
