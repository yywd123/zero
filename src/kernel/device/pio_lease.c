#include <kernel/pio_lease.h>

#include <utils/lock.h>
#include <utils/memutils.h>

static pio_lease_t leases[PIO_LEASE_CAPACITY];
static raw_spinlock_t lease_lock;

static bool ranges_overlap(uint16_t first_base, uint16_t first_length,
		uint16_t second_base, uint16_t second_length) {
	uint32_t first_end = (uint32_t)first_base + first_length;
	uint32_t second_end = (uint32_t)second_base + second_length;
	return first_base < second_end && second_base < first_end;
}

int pio_lease_acquire(uint16_t base, uint16_t length, const void *owner) {
	if(length == 0 || !owner || (uint32_t)base + length > UINT32_C(0x10000))
		return -EINVAL;
	raw_spinlock_acquire(&lease_lock);
	for(size_t i = 0; i < PIO_LEASE_CAPACITY; i++) {
		const pio_lease_t *lease = &leases[i];
		if(!lease->occupied) continue;
		/* 同一 owner 重复申请同一段是幂等的，不产生第二份租约。 */
		if(lease->owner == owner && lease->base == base
				&& lease->length == length) {
			raw_spinlock_release(&lease_lock);
			return 0;
		}
		if(ranges_overlap(base, length, lease->base, lease->length)) {
			raw_spinlock_release(&lease_lock);
			return -EEXIST;
		}
	}
	for(size_t i = 0; i < PIO_LEASE_CAPACITY; i++) {
		if(leases[i].occupied) continue;
		leases[i] = (pio_lease_t) {
			.occupied = true,
			.base = base,
			.length = length,
			.owner = owner,
		};
		raw_spinlock_release(&lease_lock);
		return 0;
	}
	raw_spinlock_release(&lease_lock);
	return -ENOSPC;
}

void pio_lease_release_owner(const void *owner) {
	if(!owner) return;
	raw_spinlock_acquire(&lease_lock);
	for(size_t i = 0; i < PIO_LEASE_CAPACITY; i++)
		if(leases[i].occupied && leases[i].owner == owner)
			leases[i] = (pio_lease_t) {0};
	raw_spinlock_release(&lease_lock);
}

bool pio_lease_owner_holds(const void *owner) {
	if(!owner) return false;
	raw_spinlock_acquire(&lease_lock);
	bool held = false;
	for(size_t i = 0; i < PIO_LEASE_CAPACITY; i++)
		if(leases[i].occupied && leases[i].owner == owner) {
			held = true;
			break;
		}
	raw_spinlock_release(&lease_lock);
	return held;
}

void pio_lease_test_reset(void) {
	raw_spinlock_acquire(&lease_lock);
	memset(leases, 0, sizeof(leases));
	raw_spinlock_release(&lease_lock);
}
