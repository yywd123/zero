#include <kernel/physical_resource_registry.h>
#include <kernel/paging.h>

#include <utils/lock.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

typedef struct protected_interval {
	uint64_t base;
	uint64_t length;
	uint32_t kinds;
	bool occupied;
} protected_interval_t;

typedef struct physical_resource_slot {
	physical_resource_publication_t publication;
	physical_resource_publication_t pending_publication;
	physical_resource_lease_t *subscribers[PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY];
	uint64_t generation;
	uint16_t subscriber_count;
	bool occupied;
	bool draining;
} physical_resource_slot_t;

static protected_interval_t protected_intervals[
	PHYSICAL_RESOURCE_PROTECTED_CAPACITY];
static physical_resource_slot_t resources[PHYSICAL_RESOURCE_REGISTRY_CAPACITY];
static uint64_t next_registry_generation = 1;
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

static bool identity_valid(const physical_resource_identity_t *identity) {
	if(!identity) return false;
	uint8_t value = 0;
	for(size_t i = 0; i < sizeof(identity->bytes); i++) value |= identity->bytes[i];
	return value != 0;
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

static bool publication_equal(const physical_resource_publication_t *first,
		const physical_resource_publication_t *second) {
	return memcmp(first, second, sizeof(*first)) == 0;
}

static int publication_validate(const physical_resource_publication_t *publication) {
	if(!publication || !identity_valid(&publication->device_identity)
			|| publication->device_generation == 0
			|| publication->resource_identity == 0
			|| !interval_valid(publication->physical_base, publication->length)
			|| publication->page_granularity == 0
			|| (publication->page_granularity & (publication->page_granularity - 1))
			|| (publication->physical_base & (publication->page_granularity - 1))
			|| (publication->length & (publication->page_granularity - 1))
			|| publication->cache_policy < PHYSICAL_RESOURCE_CACHE_UC
			|| publication->cache_policy > PHYSICAL_RESOURCE_CACHE_WC
			|| (publication->flags & ~PHYSICAL_RESOURCE_FLAG_MASK) != 0)
		return -EINVAL;
#if !defined(QEMU_INTEGRATION_TEST) && !defined(ZERO_HOST_TEST)
	if(publication->flags & PHYSICAL_RESOURCE_FLAG_TEST_ONLY) return -EPERM;
#endif
	if((publication->flags & PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE)
			&& !(publication->flags & PHYSICAL_RESOURCE_FLAG_TEST_ONLY))
		return -EINVAL;
	return 0;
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

int physical_resource_registry_publish(
		const physical_resource_publication_t *publication) {
	int validation = publication_validate(publication);
	if(validation != 0) return validation;
	bool paging_fixture = (publication->flags
		& (PHYSICAL_RESOURCE_FLAG_TEST_ONLY
			| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE))
		== (PHYSICAL_RESOURCE_FLAG_TEST_ONLY
			| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE);
	bool quarantined = publication->flags
		& PHYSICAL_RESOURCE_FLAG_DIRECT_MAP_QUARANTINED;
	if(quarantined && !paging_direct_map_range_quarantined(
			publication->physical_base, publication->length)) return -EPERM;
	irq_flags_t flags = registry_lock_acquire();
	for(size_t i = 0; i < PHYSICAL_RESOURCE_PROTECTED_CAPACITY; i++) {
		const protected_interval_t *interval = &protected_intervals[i];
		if(interval->occupied && intervals_overlap(publication->physical_base,
				publication->length, interval->base, interval->length)
				&& (((!paging_fixture && !quarantined)
					|| interval->kinds
						!= PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS))) {
			registry_lock_release(flags);
			return -EPERM;
		}
	}
	for(size_t i = 0; i < PHYSICAL_RESOURCE_REGISTRY_CAPACITY; i++) {
		physical_resource_slot_t *slot = &resources[i];
		if(!slot->occupied) continue;
		if(!memcmp(&slot->publication.device_identity,
				&publication->device_identity, sizeof(publication->device_identity))
				&& slot->publication.resource_identity
					== publication->resource_identity) {
			if(slot->draining) {
				if(!publication_equal(&slot->pending_publication, publication)) {
					registry_lock_release(flags);
					return -EBUSY;
				}
			} else {
			if(publication->device_generation
					<= slot->publication.device_generation) {
				registry_lock_release(flags);
				return -ESTALE;
			}
			physical_resource_publication_t expected = *publication;
			expected.device_generation = slot->publication.device_generation;
			if(!publication_equal(&slot->publication, &expected)) {
				registry_lock_release(flags);
				return -EPERM;
			}
			}
			if(next_registry_generation == 0
					|| next_registry_generation == UINT64_MAX) {
				registry_lock_release(flags);
				return -EOVERFLOW;
			}
			physical_resource_lease_t *notify[
				PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY];
			uint16_t notify_count = 0;
			for(uint16_t subscriber = 0;
					subscriber < PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY;
					subscriber++) {
				physical_resource_lease_t *lease = slot->subscribers[subscriber];
				if(lease && lease->pins != 0) {
					registry_lock_release(flags);
					return -EBUSY;
				}
			}
			for(uint16_t subscriber = 0;
					subscriber < PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY;
					subscriber++) {
				physical_resource_lease_t *lease = slot->subscribers[subscriber];
				if(!lease || lease->notified) continue;
				if(!lease->retain(lease->context)) {
					for(uint16_t rollback = 0; rollback < notify_count; rollback++)
						notify[rollback]->notified = false;
					registry_lock_release(flags);
					for(uint16_t rollback = 0; rollback < notify_count; rollback++)
						notify[rollback]->release(notify[rollback]->context);
					return -EKEYREVOKED;
				}
				lease->notified = true;
				notify[notify_count++] = lease;
			}
			slot->pending_publication = *publication;
			slot->draining = true;
			physical_resource_publication_t pending = slot->pending_publication;
			registry_lock_release(flags);
			int notify_error = 0;
			for(uint16_t subscriber = 0; subscriber < notify_count; subscriber++) {
				physical_resource_lease_t *lease = notify[subscriber];
				int error = lease->revoke(lease->context, &pending);
				lease->release(lease->context);
				if(error != 0 && notify_error == 0) notify_error = error;
			}
			flags = registry_lock_acquire();
			if(!slot->draining) {
				int result = publication_equal(&slot->publication, publication)
					? 0 : -ESTALE;
				registry_lock_release(flags);
				return result;
			}
			if(notify_error != 0 || slot->subscriber_count != 0) {
				for(uint16_t subscriber = 0;
						subscriber < PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY;
						subscriber++)
					if(slot->subscribers[subscriber])
						slot->subscribers[subscriber]->notified = false;
				memset(&slot->pending_publication, 0,
					sizeof(slot->pending_publication));
				slot->draining = false;
				registry_lock_release(flags);
				return notify_error != 0 ? notify_error : -EBUSY;
			}
			slot->publication = slot->pending_publication;
			memset(&slot->pending_publication, 0,
				sizeof(slot->pending_publication));
			slot->generation = next_registry_generation++;
			slot->draining = false;
			registry_lock_release(flags);
			return notify_error;
		}
		if(intervals_overlap(publication->physical_base, publication->length,
				slot->publication.physical_base, slot->publication.length)) {
			int error = slot->publication.cache_policy == publication->cache_policy
				? -EEXIST : -EADDRINUSE;
			registry_lock_release(flags);
			return error;
		}
	}
	if(next_registry_generation == 0 || next_registry_generation == UINT64_MAX) {
		registry_lock_release(flags);
		return -EOVERFLOW;
	}
	for(size_t i = 0; i < PHYSICAL_RESOURCE_REGISTRY_CAPACITY; i++) {
		physical_resource_slot_t *slot = &resources[i];
		if(slot->occupied) continue;
		slot->publication = *publication;
		slot->generation = next_registry_generation++;
		slot->occupied = true;
		registry_lock_release(flags);
		return 0;
	}
	registry_lock_release(flags);
	return -ENOSPC;
}

int physical_resource_registry_claim_mmio(
		const physical_resource_identity_t *device_identity,
		uint64_t device_generation,
		const physical_resource_mmio_request_t *request,
		physical_resource_claim_t *out_claim) {
	if(!identity_valid(device_identity) || device_generation == 0 || !request
			|| !out_claim)
		return -EINVAL;
	irq_flags_t flags = registry_lock_acquire();
	for(size_t i = 0; i < PHYSICAL_RESOURCE_REGISTRY_CAPACITY; i++) {
		const physical_resource_slot_t *slot = &resources[i];
		if(!slot->occupied
				|| slot->publication.resource_identity != request->resource_identity
				|| memcmp(&slot->publication.device_identity, device_identity,
					sizeof(*device_identity)) != 0)
			continue;
		if(slot->draining
				|| slot->publication.device_generation != device_generation) {
			registry_lock_release(flags);
			return -ESTALE;
		}
		if(slot->publication.cache_policy != PHYSICAL_RESOURCE_CACHE_UC) {
			registry_lock_release(flags);
			return -ENOTSUP;
		}
		if(slot->publication.physical_base != request->physical_base
				|| slot->publication.length != request->length
				|| slot->publication.flags != request->flags
				|| slot->publication.page_granularity != request->page_granularity
				|| slot->publication.cache_policy != request->cache_policy) {
			registry_lock_release(flags);
			return -EPERM;
		}
		*out_claim = (physical_resource_claim_t) {
			.publication = slot->publication,
			.registry_generation = slot->generation,
		};
		registry_lock_release(flags);
		return 0;
	}
	registry_lock_release(flags);
	return -ENOENT;
}

int physical_resource_registry_claim_mmio_subscribe(
		const physical_resource_identity_t *device_identity,
		uint64_t device_generation,
		const physical_resource_mmio_request_t *request,
		physical_resource_lease_t *lease, physical_resource_lease_retain_t retain,
		physical_resource_lease_release_t release,
		physical_resource_lease_revoke_t revoke, void *context,
		physical_resource_claim_t *out_claim) {
	if(!identity_valid(device_identity) || device_generation == 0 || !request
			|| !lease || !retain
			|| !release || !revoke || !context || !out_claim || lease->active)
		return -EINVAL;
	irq_flags_t flags = registry_lock_acquire();
	for(uint16_t i = 0; i < PHYSICAL_RESOURCE_REGISTRY_CAPACITY; i++) {
		physical_resource_slot_t *slot = &resources[i];
		if(!slot->occupied
				|| slot->publication.resource_identity != request->resource_identity
				|| memcmp(&slot->publication.device_identity, device_identity,
					sizeof(*device_identity)) != 0) continue;
		if(slot->draining || slot->publication.device_generation
				!= device_generation) {
			registry_lock_release(flags);
			return -ESTALE;
		}
		if(slot->publication.cache_policy != PHYSICAL_RESOURCE_CACHE_UC) {
			registry_lock_release(flags);
			return -ENOTSUP;
		}
		if(slot->publication.physical_base != request->physical_base
				|| slot->publication.length != request->length
				|| slot->publication.flags != request->flags
				|| slot->publication.page_granularity != request->page_granularity
				|| slot->publication.cache_policy != request->cache_policy) {
			registry_lock_release(flags);
			return -EPERM;
		}
		if(slot->subscriber_count == PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY) {
			registry_lock_release(flags);
			return -ENOSPC;
		}
		uint16_t subscriber = 0;
		while(subscriber < PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY
				&& slot->subscribers[subscriber]) subscriber++;
		if(subscriber == PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY
				|| !retain(context)) {
			registry_lock_release(flags);
			return subscriber == PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY
				? -ENOSPC : -EKEYREVOKED;
		}
		*out_claim = (physical_resource_claim_t) {
			.publication = slot->publication,
			.registry_generation = slot->generation,
		};
		*lease = (physical_resource_lease_t) {
			.retain = retain,
			.release = release,
			.revoke = revoke,
			.context = context,
			.registry_generation = slot->generation,
			.resource_slot = i,
			.subscriber_slot = subscriber,
			.active = true,
		};
		slot->subscribers[subscriber] = lease;
		slot->subscriber_count++;
		registry_lock_release(flags);
		return 0;
	}
	registry_lock_release(flags);
	return -ENOENT;
}

static int claim_mmio_range_subscribe(
		uint64_t physical_base, uint64_t length, uint64_t page_granularity,
		uint32_t cache_policy, uint32_t flags, physical_resource_lease_t *lease,
		physical_resource_lease_retain_t retain,
		physical_resource_lease_release_t release,
		physical_resource_lease_revoke_t revoke, void *context, bool pinned,
		physical_resource_claim_t *out_claim) {
	if(length == 0 || page_granularity == 0 || !lease || !retain || !release
			|| !revoke || !context || !out_claim || lease->active)
		return -EINVAL;
	irq_flags_t lock_flags = registry_lock_acquire();
	for(uint16_t i = 0; i < PHYSICAL_RESOURCE_REGISTRY_CAPACITY; i++) {
		physical_resource_slot_t *slot = &resources[i];
		if(!slot->occupied || slot->publication.physical_base != physical_base
				|| slot->publication.length != length
				|| slot->publication.page_granularity != page_granularity
				|| slot->publication.cache_policy != cache_policy
				|| slot->publication.flags != flags)
			continue;
		if(slot->draining) {
			registry_lock_release(lock_flags);
			return -ESTALE;
		}
		uint16_t subscriber = 0;
		while(subscriber < PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY
				&& slot->subscribers[subscriber]) subscriber++;
		if(subscriber == PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY
				|| !retain(context)) {
			registry_lock_release(lock_flags);
			return subscriber == PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY
				? -ENOSPC : -EKEYREVOKED;
		}
		*out_claim = (physical_resource_claim_t) {
			.publication = slot->publication,
			.registry_generation = slot->generation,
		};
		*lease = (physical_resource_lease_t) {
			.retain = retain,
			.release = release,
			.revoke = revoke,
			.context = context,
			.registry_generation = slot->generation,
			.resource_slot = i,
			.subscriber_slot = subscriber,
			.active = true,
			.pins = pinned ? 1 : 0,
		};
		slot->subscribers[subscriber] = lease;
		slot->subscriber_count++;
		registry_lock_release(lock_flags);
		return 0;
	}
	registry_lock_release(lock_flags);
	return -ENOENT;
}

int physical_resource_registry_claim_mmio_range_subscribe(
		uint64_t physical_base, uint64_t length, uint64_t page_granularity,
		uint32_t cache_policy, uint32_t flags, physical_resource_lease_t *lease,
		physical_resource_lease_retain_t retain,
		physical_resource_lease_release_t release,
		physical_resource_lease_revoke_t revoke, void *context,
		physical_resource_claim_t *out_claim) {
	return claim_mmio_range_subscribe(physical_base, length, page_granularity,
		cache_policy, flags, lease, retain, release, revoke, context, false,
		out_claim);
}

int physical_resource_registry_claim_mmio_range_subscribe_pinned(
		uint64_t physical_base, uint64_t length, uint64_t page_granularity,
		uint32_t cache_policy, uint32_t flags, physical_resource_lease_t *lease,
		physical_resource_lease_retain_t retain,
		physical_resource_lease_release_t release,
		physical_resource_lease_revoke_t revoke, void *context,
		physical_resource_claim_t *out_claim) {
	return claim_mmio_range_subscribe(physical_base, length, page_granularity,
		cache_policy, flags, lease, retain, release, revoke, context, true,
		out_claim);
}

void physical_resource_registry_lease_release(physical_resource_lease_t *lease) {
	if(!lease || !lease->active) return;
	physical_resource_lease_release_t release = NULL;
	void *context = NULL;
	irq_flags_t flags = registry_lock_acquire();
	if(lease->pins != 0) {
		registry_lock_release(flags);
		panic("physical registry: releasing pinned lease");
	}
	if(lease->active && lease->resource_slot < PHYSICAL_RESOURCE_REGISTRY_CAPACITY
			&& lease->subscriber_slot < PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY) {
		physical_resource_slot_t *slot = &resources[lease->resource_slot];
		if(slot->subscribers[lease->subscriber_slot] != lease)
			panic("physical registry: lease slot mismatch");
		slot->subscribers[lease->subscriber_slot] = NULL;
		if(slot->subscriber_count == 0)
			panic("physical registry: subscriber count underflow");
		slot->subscriber_count--;
		release = lease->release;
		context = lease->context;
		lease->active = false;
	}
	registry_lock_release(flags);
	if(release) release(context);
}



void physical_resource_registry_lease_unpin(physical_resource_lease_t *lease) {
	if(!lease) return;
	irq_flags_t flags = registry_lock_acquire();
	if(lease->pins == 0) {
		registry_lock_release(flags);
		panic("physical registry: lease pin underflow");
	}
	lease->pins--;
	registry_lock_release(flags);
}

int physical_resource_registry_validate_claim(
		const physical_resource_claim_t *claim) {
	if(!claim || claim->registry_generation == 0) return -EINVAL;
	irq_flags_t flags = registry_lock_acquire();
	for(size_t i = 0; i < PHYSICAL_RESOURCE_REGISTRY_CAPACITY; i++) {
		const physical_resource_slot_t *slot = &resources[i];
		if(slot->occupied && !slot->draining
				&& slot->generation == claim->registry_generation) {
			int result = publication_equal(&slot->publication, &claim->publication)
				? 0 : -ESTALE;
			registry_lock_release(flags);
			return result;
		}
	}
	registry_lock_release(flags);
	return -ESTALE;
}

#ifdef ZERO_HOST_TEST
void physical_resource_registry_test_reset(void) {
	irq_flags_t flags = registry_lock_acquire();
	for(size_t i = 0; i < PHYSICAL_RESOURCE_REGISTRY_CAPACITY; i++)
		if(resources[i].subscriber_count != 0)
			panic("physical registry: reset with live subscribers");
	memset(protected_intervals, 0, sizeof(protected_intervals));
	memset(resources, 0, sizeof(resources));
	if(next_registry_generation == UINT64_MAX) next_registry_generation = 1;
	else next_registry_generation++;
	registry_lock_release(flags);
}
#endif
