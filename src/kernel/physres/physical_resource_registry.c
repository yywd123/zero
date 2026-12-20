#include <kernel/physical_resource_registry.h>

#include <utils/lock.h>
#include <utils/memutils.h>

typedef struct protected_interval {
	uint64_t base;
	uint64_t length;
	uint32_t kinds;
	bool occupied;
} protected_interval_t;

static protected_interval_t protected_intervals[
	PHYSICAL_RESOURCE_PROTECTED_CAPACITY];
static irq_spinlock_t registry_lock = {0};

static irq_flags_t registry_lock_acquire(void) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&registry_lock);
	return 0;
#else
	return irq_spinlock_acquire(&registry_lock);
#endif
}

static void registry_lock_release(irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&registry_lock);
#else
	irq_spinlock_release(&registry_lock, flags);
#endif
}

static bool interval_valid(uint64_t base, uint64_t length) {
	return length != 0 && base <= UINT64_MAX - (length - 1);
}

static bool intervals_overlap(uint64_t first_base, uint64_t first_length,
		uint64_t second_base, uint64_t second_length) {
	uint64_t first_last = first_base + first_length - 1;
	uint64_t second_last = second_base + second_length - 1;
	return first_base <= second_last && second_base <= first_last;
}

int physical_resource_registry_protect(uint64_t base, uint64_t length,
		uint32_t kinds) {
	if(!interval_valid(base, length) || kinds == 0
			|| (kinds & ~PHYSICAL_RESOURCE_PROTECTED_MASK) != 0)
		return -EINVAL;
	irq_flags_t flags = registry_lock_acquire();
	for(size_t i = 0; i < PHYSICAL_RESOURCE_PROTECTED_CAPACITY; i++) {
		protected_interval_t *interval = &protected_intervals[i];
		if(!interval->occupied) continue;
		if(interval->base == base && interval->length == length) {
			interval->kinds |= kinds;
			registry_lock_release(flags);
			return 0;
		}
	}
	for(size_t i = 0; i < PHYSICAL_RESOURCE_PROTECTED_CAPACITY; i++) {
		protected_interval_t *interval = &protected_intervals[i];
		if(interval->occupied) continue;
		*interval = (protected_interval_t) {
			.base = base,
			.length = length,
			.kinds = kinds,
			.occupied = true,
		};
		registry_lock_release(flags);
		return 0;
	}
	registry_lock_release(flags);
	return -ENOSPC;
}

int physical_resource_registry_check_protected(uint64_t base, uint64_t length,
		uint32_t kinds) {
	if(!interval_valid(base, length) || kinds == 0) return -EINVAL;
	int ret = 0;
	irq_flags_t flags = registry_lock_acquire();
	for(size_t i = 0; i < PHYSICAL_RESOURCE_PROTECTED_CAPACITY; i++) {
		const protected_interval_t *interval = &protected_intervals[i];
		if(!interval->occupied || (interval->kinds & kinds) == 0) continue;
		if(intervals_overlap(base, length, interval->base, interval->length)) {
			ret = -EPERM;
			break;
		}
	}
	registry_lock_release(flags);
	return ret;
}

#ifdef ZERO_HOST_TEST
void physical_resource_registry_test_reset(void) {
	irq_flags_t flags = registry_lock_acquire();
	memset(protected_intervals, 0, sizeof(protected_intervals));
	registry_lock_release(flags);
}
#endif
