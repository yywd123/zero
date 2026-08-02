#include <kernel/address_space.h>

#include <kernel/futex.h>
#include <kernel/process.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif
#include <utils/debug.h>
#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
static address_space_test_user_range_backend_t test_user_range_backend;

void address_space_set_test_user_range_backend(
		const address_space_test_user_range_backend_t *backend) {
	test_user_range_backend = backend
		? *backend : (address_space_test_user_range_backend_t){0};
}
#endif

#define ADDRESS_SPACE_USER_RETURN_WRITER BIT(31)
#define ADDRESS_SPACE_USER_RETURN_READERS_MASK \
	(ADDRESS_SPACE_USER_RETURN_WRITER - 1)

static volatile uint64_t address_space_next_identity = 1;

int address_space_identity_allocate(uint64_t *out_identity) {
	if(!out_identity) return -EINVAL;
	uint64_t identity = atomic_load(&address_space_next_identity, ATOMIC_RELAXED);
	while(identity != UINT64_MAX) {
		if(atomic_compare_exchange_weak(&address_space_next_identity, &identity,
				identity + 1, ATOMIC_ACQ_REL, ATOMIC_RELAXED)) {
			*out_identity = identity;
			return 0;
		}
	}
	return -EOVERFLOW;
}

bool address_space_user_range_allowed(uintptr_t vaddr, size_t size) {
	if(size == 0 || vaddr < USER_VADDR_MIN || vaddr >= USER_VADDR_MAX)
		return false;
	return size <= USER_VADDR_MAX - vaddr;
}

void address_space_begin_drain(address_space_t *address_space,
		bool was_process_active) {
	if(!address_space) return;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->lifecycle_lock);
	atomic_store(&address_space->state,
		was_process_active ? ADDRESS_SPACE_DRAINING : ADDRESS_SPACE_QUIESCENT,
		ATOMIC_RELEASE);
	ranked_spinlock_release(&address_space->lifecycle_lock, irq_flags);
}

void address_space_terminate_futex_waiters(address_space_t *address_space) {
	if(!address_space) return;
	futex_invalidation_batch_t batch;
	futex_invalidation_batch_init(&batch);
	irq_flags_t flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	futex_address_space_invalidate_locked(address_space, USER_VADDR_MIN,
		USER_VADDR_MAX - USER_VADDR_MIN, WAIT_RESULT_THREAD_DEATH, &batch);
	ranked_spinlock_release(&address_space->page_table_lock, flags);
	futex_invalidation_complete(&batch);
}

bool address_space_mark_quiescent(address_space_t *address_space) {
	if(!address_space) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->lifecycle_lock);
	address_space_state_t state = address_space_state_load(address_space);
	bool quiescent = state == ADDRESS_SPACE_QUIESCENT;
	if(state == ADDRESS_SPACE_DRAINING
			&& atomic_load(&address_space->active_refs, ATOMIC_ACQUIRE) == 0) {
		atomic_store(&address_space->state, ADDRESS_SPACE_QUIESCENT,
			ATOMIC_RELEASE);
		quiescent = true;
	}
	ranked_spinlock_release(&address_space->lifecycle_lock, irq_flags);
	return quiescent;
}

bool address_space_try_reserve_active(address_space_t *address_space) {
	if(!address_space) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->lifecycle_lock);
	bool reserved = address_space_state_load(address_space)
		== ADDRESS_SPACE_ACTIVE;
	if(reserved)
		atomic_add_fetch(&address_space->active_refs, 1, ATOMIC_RELAXED);
	ranked_spinlock_release(&address_space->lifecycle_lock, irq_flags);
	return reserved;
}

bool address_space_try_reserve_operation(address_space_t *address_space) {
	return address_space_try_reserve_active(address_space);
}

bool address_space_try_reserve_user_return(address_space_t *address_space) {
	if(!address_space) return false;
	uint32_t gate = atomic_load(&address_space->user_return_gate,
		ATOMIC_ACQUIRE);
	while(!(gate & ADDRESS_SPACE_USER_RETURN_WRITER)) {
		if((gate & ADDRESS_SPACE_USER_RETURN_READERS_MASK)
				== ADDRESS_SPACE_USER_RETURN_READERS_MASK)
			panic("address_space: user-return reader overflow");
		uint32_t desired = gate + 1;
		if(atomic_compare_exchange_weak(&address_space->user_return_gate,
				&gate, desired, ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			return true;
	}
	return false;
}

void address_space_release_user_return(address_space_t *address_space) {
	if(!address_space) return;
	uint32_t previous = atomic_fetch_add(&address_space->user_return_gate,
		(uint32_t)-1, ATOMIC_RELEASE);
	if((previous & ADDRESS_SPACE_USER_RETURN_READERS_MASK) == 0)
		panic("address_space: user-return reader underflow");
}

void address_space_exclude_user_return(address_space_t *address_space) {
	if(!address_space) return;
	uint32_t gate = atomic_load(&address_space->user_return_gate,
		ATOMIC_RELAXED);
	while(1) {
		if(gate & ADDRESS_SPACE_USER_RETURN_WRITER) {
			paging_service_pending_tlb();
			asm volatile("pause");
			gate = atomic_load(&address_space->user_return_gate,
				ATOMIC_RELAXED);
			continue;
		}
		uint32_t desired = gate | ADDRESS_SPACE_USER_RETURN_WRITER;
		if(atomic_compare_exchange_weak(&address_space->user_return_gate,
				&gate, desired, ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			break;
	}
	while(atomic_load(&address_space->user_return_gate, ATOMIC_ACQUIRE)
			& ADDRESS_SPACE_USER_RETURN_READERS_MASK)
		asm volatile("pause");
}

void address_space_allow_user_return(address_space_t *address_space) {
	if(!address_space) return;
	uint32_t previous = atomic_fetch_add(&address_space->user_return_gate,
		(uint32_t)-ADDRESS_SPACE_USER_RETURN_WRITER, ATOMIC_RELEASE);
	if(previous != ADDRESS_SPACE_USER_RETURN_WRITER)
		panic("address_space: invalid user-return writer release gate=%x",
			previous);
}

void address_space_release_active(address_space_t *address_space) {
	if(!address_space) return;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->lifecycle_lock);
	uint32_t references = atomic_load(&address_space->active_refs,
		ATOMIC_RELAXED);
	if(references == 0) panic("address_space: active reference underflow");
	bool last = references == 1;
	if(last) {
		process_t *owner = address_space->owner;
		address_space_state_t state = address_space_state_load(address_space);
		if(owner && (state == ADDRESS_SPACE_DRAINING
					|| state == ADDRESS_SPACE_QUIESCENT)
				&& process_state_load(owner) == PROCESS_DYING
				&& atomic_load(&owner->thread_count, ATOMIC_ACQUIRE) == 0)
			process_retire_after_active_release(owner);
	}
	atomic_store(&address_space->active_refs, references - 1, ATOMIC_RELEASE);
	ranked_spinlock_release(&address_space->lifecycle_lock, irq_flags);
#ifdef QEMU_INTEGRATION_TEST
	if(last) qemu_test_address_space_last_release_hook();
#endif
}

bool address_space_user_access_ok_under_active_ref(address_space_t *address_space,
		uintptr_t vaddr, uint32_t access) {
	if(!address_space || !address_space->pgd) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	bool allowed = paging_user_is_accessible(address_space->pgd, vaddr, access);
	ranked_spinlock_release(&address_space->page_table_lock, irq_flags);
	return allowed;
}

bool address_space_user_stack_range_ok_under_active_ref(
		address_space_t *address_space, uintptr_t vaddr, size_t size) {
	if(!address_space || !address_space->pgd) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	bool allowed = paging_user_stack_check_range(address_space->pgd, vaddr, size);
	ranked_spinlock_release(&address_space->page_table_lock, irq_flags);
	return allowed;
}

bool address_space_user_access_ok(address_space_t *address_space,
		uintptr_t vaddr, uint32_t access) {
	if(!address_space_try_reserve_operation(address_space)) return false;
	bool allowed = address_space_user_access_ok_under_active_ref(
		address_space, vaddr, access);
	address_space_release_active(address_space);
	return allowed;
}

bool address_space_user_stack_range_ok(address_space_t *address_space,
		uintptr_t vaddr, size_t size) {
	if(!address_space_try_reserve_operation(address_space)) return false;
	bool allowed = address_space_user_stack_range_ok_under_active_ref(
		address_space, vaddr, size);
	address_space_release_active(address_space);
	return allowed;
}

int address_space_user_range_stabilize(address_space_t *address_space,
		uintptr_t vaddr, size_t size, uint32_t access,
		address_space_user_range_reservation_t *reservation) {
	address_space_user_range_t range = {
		.vaddr = vaddr,
		.size = size,
	};
	return address_space_user_ranges_stabilize(address_space, &range, 1,
		access, reservation);
}

int address_space_user_ranges_stabilize(address_space_t *address_space,
		const address_space_user_range_t *ranges, size_t range_count,
		uint32_t access, address_space_user_range_reservation_t *reservation) {
	if(!address_space || !ranges || range_count == 0 || !reservation || access == 0
			|| (access & ~USER_ACCESS_MASK))
		return -EINVAL;
#ifdef ZERO_HOST_TEST
	if(test_user_range_backend.stabilize) {
		if(range_count == 1)
			return test_user_range_backend.stabilize(address_space,
				ranges[0].vaddr, ranges[0].size, access, reservation);
		for(size_t i = 0; i < range_count; i++) {
			address_space_user_range_reservation_t temporary = {0};
			int ret = test_user_range_backend.stabilize(address_space,
				ranges[i].vaddr, ranges[i].size, access, &temporary);
			if(ret != 0) return ret;
			if(test_user_range_backend.release)
				test_user_range_backend.release(&temporary);
		}
		memset(reservation, 0, sizeof(*reservation));
		return 0;
	}
#endif
	for(size_t i = 0; i < range_count; i++)
		if(!address_space_user_range_allowed(ranges[i].vaddr, ranges[i].size))
			return -EINVAL;
	memset(reservation, 0, sizeof(*reservation));
	if(!address_space_try_reserve_operation(address_space)) return -EPIPE;
	address_space_exclude_user_return(address_space);
	irq_flags_t flags = ranked_spinlock_acquire(&address_space->page_table_lock);
	bool valid = true;
	for(size_t i = 0; i < range_count && valid; i++) {
		uintptr_t page = ranges[i].vaddr & ~MEM_4KMASK;
		uintptr_t last = (ranges[i].vaddr + ranges[i].size - 1) & ~MEM_4KMASK;
		while(1) {
			if(!paging_user_is_accessible(address_space->pgd, page, access)) {
				valid = false;
				break;
			}
			if(page == last) break;
			page += MEM_4K;
		}
	}
	ranked_spinlock_release(&address_space->page_table_lock, flags);
	if(!valid) {
		address_space_allow_user_return(address_space);
		address_space_release_active(address_space);
		return -EFAULT;
	}
	reservation->address_space = address_space;
	reservation->vaddr = ranges[0].vaddr;
	reservation->size = ranges[0].size;
	reservation->active = true;
	return 0;
}

void address_space_user_range_release(
		address_space_user_range_reservation_t *reservation) {
	if(!reservation || !reservation->active || !reservation->address_space)
		return;
#ifdef ZERO_HOST_TEST
	if(test_user_range_backend.release) {
		test_user_range_backend.release(reservation);
		return;
	}
#endif
	address_space_t *address_space = reservation->address_space;
	reservation->active = false;
	reservation->address_space = NULL;
	address_space_allow_user_return(address_space);
	address_space_release_active(address_space);
}

int address_space_translate(address_space_t *address_space, uintptr_t vaddr,
		uintptr_t *out_paddr) {
	if(!address_space || !out_paddr) return -EINVAL;
	*out_paddr = 0;
	if(!address_space_try_reserve_operation(address_space)) return -EPIPE;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	int ret = paging_translate(address_space->pgd, vaddr, out_paddr);
	ranked_spinlock_release(&address_space->page_table_lock, irq_flags);
	address_space_release_active(address_space);
	return ret;
}
