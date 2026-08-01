/*
 * Architecture-independent lock layer.
 *
 * The public API lives in <utils/lock.h>. This file implements ranked
 * spinlocks and their debug lock-order bookkeeping; the x86 raw/IRQ-safe
 * primitives remain in src/arch/x86_64/lib/lock.S. The lockdep_* helpers are
 * private implementation details, not a separate public lockdep subsystem.
 */
#include <utils/lock.h>

#include <kernel/cpu.h>

#include <utils/debug.h>

void ranked_spinlock_init(ranked_spinlock_t *lock, lock_rank_t rank,
		const char *name) {
	if(!lock || rank == 0) panic("lockdep: invalid ranked lock init");
	lock->raw.lock = 0;
	lock->rank = rank;
	lock->name = name;
}

static void lockdep_will_acquire(ranked_spinlock_t *lock) {
	cpu_t volatile *cpu = per_cpu;
#ifdef ZERO_HOST_TEST
	if(!cpu) return;
#endif
	if(cpu->lockdep_depth >= LOCKDEP_MAX_HELD)
		panic("lockdep: held-lock stack overflow acquiring %s", lock->name);
	for(uint8_t i = 0; i < cpu->lockdep_depth; i++) {
		if(cpu->lockdep_held[i].lock == lock)
			panic("lockdep: recursive acquire %s", lock->name);
	}
	if(cpu->lockdep_depth == 0) return;
	uint8_t top = cpu->lockdep_depth - 1;
	uint16_t held_rank = cpu->lockdep_held[top].rank;
	const void *held_lock = cpu->lockdep_held[top].lock;
	if(lock->rank < held_rank
			|| (lock->rank == held_rank && (uintptr_t)lock <= (uintptr_t)held_lock))
		panic("lockdep: order inversion held=%s(%u,%p) next=%s(%u,%p)",
			cpu->lockdep_held[top].name, held_rank, held_lock,
			lock->name, lock->rank, (void *)lock);
}

static void lockdep_did_acquire(ranked_spinlock_t *lock) {
	cpu_t volatile *cpu = per_cpu;
#ifdef ZERO_HOST_TEST
	if(!cpu) return;
#endif
	uint8_t depth = cpu->lockdep_depth;
	cpu->lockdep_held[depth].lock = lock;
	cpu->lockdep_held[depth].rank = lock->rank;
	cpu->lockdep_held[depth].name = lock->name;
	atomic_store(&cpu->lockdep_depth, depth + 1, ATOMIC_RELEASE);
}

irq_flags_t ranked_spinlock_acquire(ranked_spinlock_t *lock) {
	if(!lock || lock->rank == 0) panic("lockdep: acquiring uninitialized lock");
	irq_flags_t flags = 0;
#if !__STDC_HOSTED__ && !defined(ZERO_HOST_TEST)
	asm volatile("pushfq; cli; popq %0" : "=r"(flags) : : "memory");
#endif
	lockdep_will_acquire(lock);
	raw_spinlock_acquire(&lock->raw);
	lockdep_did_acquire(lock);
	return flags;
}

int ranked_spinlock_try_acquire(ranked_spinlock_t *lock, irq_flags_t *flags) {
	if(!lock || !flags || lock->rank == 0)
		panic("lockdep: try-acquiring invalid lock");
	irq_flags_t saved_flags = 0;
#if !__STDC_HOSTED__ && !defined(ZERO_HOST_TEST)
	asm volatile("pushfq; cli; popq %0" : "=r"(saved_flags) : : "memory");
#endif
	lockdep_will_acquire(lock);
	if(!raw_spinlock_try_acquire(&lock->raw)) {
#if !__STDC_HOSTED__ && !defined(ZERO_HOST_TEST)
		asm volatile("pushq %0; popfq" : : "r"(saved_flags) : "memory");
#endif
		return 0;
	}
	*flags = saved_flags;
	lockdep_did_acquire(lock);
	return 1;
}

void ranked_spinlock_release(ranked_spinlock_t *lock, irq_flags_t flags) {
	cpu_t volatile *cpu = per_cpu;
#ifdef ZERO_HOST_TEST
	if(!cpu) {
		if(!lock) panic("lockdep: release invalid lock");
		raw_spinlock_release(&lock->raw);
		(void)flags;
		return;
	}
#endif
	if(!lock || cpu->lockdep_depth == 0)
		panic("lockdep: release without acquire");
	uint8_t top = cpu->lockdep_depth - 1;
	if(cpu->lockdep_held[top].lock != lock)
		panic("lockdep: non-LIFO release top=%s release=%s",
			cpu->lockdep_held[top].name, lock->name);
	atomic_store(&cpu->lockdep_depth, top, ATOMIC_RELEASE);
	raw_spinlock_release(&lock->raw);
#if !__STDC_HOSTED__ && !defined(ZERO_HOST_TEST)
	asm volatile("pushq %0; popfq" : : "r"(flags) : "memory");
#else
	(void)flags;
#endif
}
