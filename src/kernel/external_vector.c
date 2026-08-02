#include <kernel/external_vector.h>

#include <kernel/intr.h>
#include <kernel/apic.h>
#include <utils/lock.h>

#define EXTERNAL_VECTOR_DYNAMIC_COUNT \
	(EXTERNAL_VECTOR_DYNAMIC_LAST - EXTERNAL_VECTOR_DYNAMIC_FIRST + 1U)

static irq_spinlock_t external_vector_lock = {0};
static uint64_t external_vector_allocated;
static uint64_t external_vector_quarantined;
#ifdef ZERO_HOST_TEST
static int external_vector_release_fault;
#endif

static irq_flags_t external_vector_lock_acquire(void) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&external_vector_lock);
	return 0;
#else
	return irq_spinlock_acquire(&external_vector_lock);
#endif
}

static void external_vector_lock_release(irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&external_vector_lock);
#else
	irq_spinlock_release(&external_vector_lock, flags);
#endif
}

static bool external_vector_reserved(uint8_t vector) {
	return vector == INTERRUPT_VECTOR_APIC_TIMER
		|| vector == INTERRUPT_VECTOR_SYSCALL
		|| vector == INTERRUPT_VECTOR_SCHED_YIELD
		|| vector == INTERRUPT_VECTOR_SCHED_RESCHEDULE
		|| vector == INTERRUPT_VECTOR_TLB_SHOOTDOWN
		|| vector == APIC_SPURIOUS_VECTOR;
}

int external_vector_allocate(uint8_t *out_vector) {
	if(!out_vector) return -EINVAL;
	irq_flags_t flags = external_vector_lock_acquire();
	for(uint16_t vector = EXTERNAL_VECTOR_DYNAMIC_FIRST;
			vector <= EXTERNAL_VECTOR_DYNAMIC_LAST; vector++) {
		uint64_t bit = UINT64_C(1) << (vector - EXTERNAL_VECTOR_DYNAMIC_FIRST);
		if(external_vector_reserved((uint8_t)vector)
				|| ((external_vector_allocated | external_vector_quarantined) & bit))
			continue;
		external_vector_allocated |= bit;
		*out_vector = (uint8_t)vector;
		external_vector_lock_release(flags);
		return 0;
	}
	external_vector_lock_release(flags);
	return -ENOSPC;
}

static int external_vector_release(uint8_t vector, bool quarantine) {
	if(vector < EXTERNAL_VECTOR_DYNAMIC_FIRST
			|| vector > EXTERNAL_VECTOR_DYNAMIC_LAST
			|| external_vector_reserved(vector)) return -EINVAL;
	uint64_t bit = UINT64_C(1) << (vector - EXTERNAL_VECTOR_DYNAMIC_FIRST);
	irq_flags_t flags = external_vector_lock_acquire();
#ifdef ZERO_HOST_TEST
	if(external_vector_release_fault) {
		int error = external_vector_release_fault;
		external_vector_release_fault = 0;
		external_vector_lock_release(flags);
		return error;
	}
#endif
	if(!(external_vector_allocated & bit)) {
		external_vector_lock_release(flags);
		return -ENOENT;
	}
	external_vector_allocated &= ~bit;
	if(quarantine) external_vector_quarantined |= bit;
	external_vector_lock_release(flags);
	return 0;
}

int external_vector_cancel(uint8_t vector) {
	return external_vector_release(vector, false);
}

int external_vector_retire(uint8_t vector) {
	return external_vector_release(vector, true);
}

#ifdef ZERO_HOST_TEST
void external_vector_test_reset(void) {
	irq_flags_t flags = external_vector_lock_acquire();
	external_vector_allocated = 0;
	external_vector_quarantined = 0;
	external_vector_release_fault = 0;
	external_vector_lock_release(flags);
}

void external_vector_test_fail_release_once(int error) {
	irq_flags_t flags = external_vector_lock_acquire();
	external_vector_release_fault = error;
	external_vector_lock_release(flags);
}
#endif
