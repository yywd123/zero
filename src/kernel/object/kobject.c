#include <kernel/kobject.h>

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/lock.h>

#if !__STDC_HOSTED__
#include <kernel/cpu.h>
#endif

static volatile uint64_t next_debug_id = 1;
#ifdef ZERO_HOST_TEST
static kobject_test_retire_t test_retire;
#endif
#if !__STDC_HOSTED__
static irq_spinlock_t retire_lock;
static kobject_t *retire_head;
static kobject_t *retire_tail;
static volatile uintptr_t retire_reaper_owner;
#endif

void kobject_init(kobject_t *object, kobject_type_t type,
	kobject_release_t release) {
	if(!object || !release) panic("kobject: invalid initialization");
	object->type = type;
	object->strong_refs = 1;
	object->lifecycle = KOBJECT_LIVE;
	object->debug_id = atomic_fetch_add(&next_debug_id, 1, ATOMIC_RELAXED);
	object->release = release;
	object->retire_next = NULL;
	object->retire_queued = false;
}

#ifdef ZERO_HOST_TEST
void kobject_set_test_retire(kobject_test_retire_t retire) {
	test_retire = retire;
}
#endif

bool kobject_try_get(kobject_t *object) {
	if(!object) return false;
	uint32_t references = atomic_load(&object->strong_refs, ATOMIC_RELAXED);
	while(references != 0 && references != UINT32_MAX) {
		if(atomic_compare_exchange_weak(&object->strong_refs, &references,
				references + 1, ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			return true;
	}
	return false;
}

bool kobject_try_get_live(kobject_t *object) {
	if(!object) return false;

	/*
	 * 先取得内存生命周期引用，再以 acquire 重读逻辑生命周期。
	 * closing 若在线性化点前发布，二次检查会撤销引用；若在其后发布，
	 * 当前操作属于 closing 之前已经开始的 operation，可以安全完成。
	 */
	if(!kobject_try_get(object)) return false;
	if(atomic_load(&object->lifecycle, ATOMIC_ACQUIRE) == KOBJECT_LIVE)
		return true;

	kobject_put(object);
	return false;
}

int kobject_begin_close(kobject_t *object) {
	if(!object) return -EINVAL;

	uint32_t expected = KOBJECT_LIVE;
	while(expected == KOBJECT_LIVE) {
		if(atomic_compare_exchange_weak(&object->lifecycle, &expected,
				KOBJECT_CLOSING, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
			return 0;
	}
	return -EOBJCLOSED;
}

void kobject_put(kobject_t *object) {
	if(!object) return;
	uint32_t references = atomic_load(&object->strong_refs, ATOMIC_RELAXED);
	while(1) {
		if(references == 0)
			panic("kobject: reference underflow id=%lu type=%u",
				object->debug_id, object->type);
		if(atomic_compare_exchange_weak(&object->strong_refs, &references,
				references - 1, ATOMIC_ACQ_REL, ATOMIC_RELAXED))
			break;
	}
	if(references == 1) {
#ifdef ZERO_HOST_TEST
		if(test_retire && test_retire(object)) return;
#endif
#if !__STDC_HOSTED__
		cpu_t volatile *cpu = per_cpu;
		if(cpu->lockdep_depth != 0) {
			uint8_t top = cpu->lockdep_depth - 1;
			panic("kobject: last-put under ranked lock id=%lu type=%u held=%s",
				object->debug_id, object->type, cpu->lockdep_held[top].name);
		}
#endif
#if !__STDC_HOSTED__
		irq_flags_t flags = irq_spinlock_acquire(&retire_lock);
		if(object->retire_queued)
			panic("kobject: duplicate retire id=%lu type=%u",
				object->debug_id, object->type);
		object->retire_queued = true;
		object->retire_next = NULL;
		if(retire_tail) retire_tail->retire_next = object;
		else retire_head = object;
		retire_tail = object;
		irq_spinlock_release(&retire_lock, flags);
#else
		object->release(object);
#endif
	}
}

void kobject_reap(size_t budget) {
#if !__STDC_HOSTED__
	uintptr_t owner = (uintptr_t)per_cpu;
	uintptr_t expected = 0;
	bool outer = false;
	while(!atomic_compare_exchange_weak(&retire_reaper_owner, &expected, owner,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
		if(expected == owner) break;
		expected = 0;
		asm volatile("pause");
	}
	if(expected == 0) outer = true;
	while(budget-- > 0) {
		if(per_cpu->lockdep_depth != 0)
			panic("kobject: reaper entered under ranked lock");
		irq_flags_t flags = irq_spinlock_acquire(&retire_lock);
		kobject_t *object = retire_head;
		if(object) {
			retire_head = object->retire_next;
			if(!retire_head) retire_tail = NULL;
			object->retire_next = NULL;
			object->retire_queued = false;
		}
		irq_spinlock_release(&retire_lock, flags);
		if(!object) break;
		if(atomic_load(&object->strong_refs, ATOMIC_ACQUIRE) != 0
				|| object->type < KOBJECT_TYPE_FIRST
				|| object->type > KOBJECT_TYPE_REAPER_LAST)
			panic("kobject: invalid retired object id=%lu type=%u refs=%u",
				object->debug_id, object->type,
				atomic_load(&object->strong_refs, ATOMIC_RELAXED));
		object->release(object);
	}
	if(outer) atomic_store(&retire_reaper_owner, 0, ATOMIC_RELEASE);
#else
	(void)budget;
#endif
}
