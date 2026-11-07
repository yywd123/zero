#include <kernel/device_claim_authority.h>

#include <kernel/address_space_mapping.h>
#include <kernel/futex.h>
#include <kernel/paging.h>
#include <kernel/syscall_descriptor.h>

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
#include <kernel/device_test_backend.h>
#endif

#define DEVICE_CLAIM_MMIO_MAPPING_MAX 8U

typedef struct device_claim_mmio_mapping {
	kobject_t object;
	address_space_mapping_t common;
	device_claim_mmio_resource_object_t *resource;
	uintptr_t paddr;
	uintptr_t vaddr;
	size_t length;
	uint32_t protections;
	uint32_t mapping_flags;
	zero_experimental_device_identity_t request_identity;
	uint64_t resource_offset;
	cap_handle_t handle;
	list_node_t claim_node;
	capability_dependency_t close_dependency;
	int last_unmap_error;
	bool mapped;
	uint8_t pool_slot;
} device_claim_mmio_mapping_t;

static device_claim_mmio_mapping_t mapping_pool[DEVICE_CLAIM_MMIO_MAPPING_MAX];
static volatile uint32_t mapping_used[DEVICE_CLAIM_MMIO_MAPPING_MAX];

typedef struct mapping_publication {
	device_claim_mmio_mapping_t *mapping;
	cap_handle_t handle;
} mapping_publication_t;

static void mapping_publish_handle(void *context) {
	mapping_publication_t *publication = context;
	atomic_store(&publication->mapping->handle, publication->handle,
		ATOMIC_RELEASE);
}

static device_claim_mmio_mapping_t *mapping_take(void) {
	for(uint8_t i = 0; i < DEVICE_CLAIM_MMIO_MAPPING_MAX; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&mapping_used[i], &expected, 1,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) continue;
		device_claim_mmio_mapping_t *mapping = &mapping_pool[i];
		memset(mapping, 0, sizeof(*mapping));
		mapping->pool_slot = i;
		return mapping;
	}
	return NULL;
}

static void mapping_pool_release(uint8_t slot) {
	uint32_t expected = 1;
	if(slot >= DEVICE_CLAIM_MMIO_MAPPING_MAX
			|| !atomic_compare_exchange_strong(&mapping_used[slot], &expected, 0,
				ATOMIC_RELEASE, ATOMIC_RELAXED))
		panic("device claim MMIO: pool release mismatch");
}

static bool mapping_retain(address_space_mapping_t *common) {
	return kobject_try_get(&container_of(common, device_claim_mmio_mapping_t,
		common)->object);
}

static void mapping_release_common(address_space_mapping_t *common) {
	kobject_put(&container_of(common, device_claim_mmio_mapping_t, common)->object);
}

static int unmap_mode(device_claim_mmio_mapping_t *mapping,
	address_space_mapping_unmap_mode_t mode, bool operation_held,
	bool writer_held);

static int mapping_unmap_common(address_space_mapping_t *common,
		address_space_mapping_unmap_mode_t mode) {
	int ret = unmap_mode(container_of(common, device_claim_mmio_mapping_t, common),
		mode, false, false);
	return ret == -EKEYREVOKED ? ADDRESS_SPACE_MAPPING_UNMAP_STALE : ret;
}

static void mapping_remove_claim_registry(device_claim_mmio_mapping_t *mapping) {
	device_claim_authority_t *claim = mapping->resource->claim;
	bool drop = false;
	raw_spinlock_acquire(&claim->operation_lock);
	if(mapping->claim_node.next != &mapping->claim_node) {
		list_remove(&mapping->claim_node);
		list_init(&mapping->claim_node);
		if(claim->mapping_count == 0)
			panic("device claim MMIO: mapping count underflow");
		claim->mapping_count--;
		drop = true;
	}
	raw_spinlock_release(&claim->operation_lock);
	if(drop) kobject_put(&mapping->object);
}

static void mapping_release(kobject_t *base) {
	device_claim_mmio_mapping_t *mapping = container_of(base,
		device_claim_mmio_mapping_t, object);
	if(mapping->mapped) panic("device claim MMIO: releasing mapped object");
	capability_dependency_detach(&mapping->close_dependency);
	kobject_put(&mapping->resource->object);
	mapping_pool_release(mapping->pool_slot);
}

static int map_pages(address_space_t *space, uintptr_t vaddr, uintptr_t paddr,
		size_t length, bool writable, paging_reclaim_batch_t *reclaim,
		size_t *out_mutated_length) {
	*out_mutated_length = 0;
#ifdef ZERO_HOST_TEST
	(void)reclaim;
	const device_test_backend_t *backend = device_test_backend_get();
	int ret = backend->map_physical
		? backend->map_physical(space, vaddr, paddr, length, writable) : -ENOTSUP;
	if(ret == 0) *out_mutated_length = length;
	return ret;
#else
	size_t mapped = 0;
	for(; mapped < length; mapped += MEM_4K) {
		int ret = paging_map_user_physical_uc_nx_unlocked(space->pgd,
			vaddr + mapped, paddr + mapped, writable);
		if(ret == 0) continue;
		*out_mutated_length = mapped;
		while(mapped != 0) {
			mapped -= MEM_4K;
			int rollback = paging_unmap_unlocked(space->pgd, vaddr + mapped,
				reclaim);
			if(rollback != 0 && rollback != -ENOENT)
				panic("device claim MMIO: partial map rollback failed");
		}
		return ret;
	}
	*out_mutated_length = length;
	return 0;
#endif
}

static int unmap_pages(address_space_t *space, uintptr_t vaddr, size_t length,
		paging_reclaim_batch_t *reclaim) {
#ifdef ZERO_HOST_TEST
	(void)reclaim;
	const device_test_backend_t *backend = device_test_backend_get();
	return backend->unmap_physical
		? backend->unmap_physical(space, vaddr, length) : -ENOTSUP;
#else
	int first_error = 0;
	for(size_t offset = 0; offset < length; offset += MEM_4K) {
		int ret = paging_unmap_unlocked(space->pgd, vaddr + offset, reclaim);
		if(ret != 0 && ret != -ENOENT && first_error == 0) first_error = ret;
	}
	return first_error;
#endif
}

static int unmap_mode(device_claim_mmio_mapping_t *mapping,
		address_space_mapping_unmap_mode_t mode, bool operation_held,
		bool writer_held) {
	if(!mapping || !kobject_try_get(&mapping->object)) return -EKEYREVOKED;
	address_space_t *space = mapping->common.address_space;
#ifndef ZERO_HOST_TEST
	bool acquired_active = mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE
		&& !operation_held && address_space_try_reserve_operation(space);
	if(mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE && !operation_held
			&& !acquired_active) {
		kobject_put(&mapping->object);
		return -EOBJCLOSED;
	}
	if(mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE && !writer_held)
		address_space_exclude_user_return(space);
	irq_flags_t page_flags = ranked_spinlock_acquire(&space->page_table_lock);
#else
	irq_flags_t page_flags = 0;
	(void)mode;
	(void)operation_held;
	(void)writer_held;
#endif
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	futex_invalidation_batch_t futex_batch;
	futex_invalidation_batch_init(&futex_batch);
#ifndef ZERO_HOST_TEST
	if(mapping->mapped)
		futex_address_space_invalidate_locked(space, mapping->vaddr,
			mapping->length, WAIT_RESULT_UNMAPPED, &futex_batch);
#endif
	int ret = mapping->mapped
		? unmap_pages(space, mapping->vaddr, mapping->length, &reclaim)
		: -EKEYREVOKED;
	if(ret == 0) {
		mapping->mapped = false;
		address_space_mapping_remove_locked(&mapping->common);
	}
#ifndef ZERO_HOST_TEST
	ranked_spinlock_release(&space->page_table_lock, page_flags);
	if(ret == 0 && mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE)
		for(size_t offset = 0; offset < mapping->length; offset += MEM_4K)
			paging_flush_tlb(space->pgd, mapping->vaddr + offset);
	if(mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE && !writer_held)
		address_space_allow_user_return(space);
	if(acquired_active) address_space_release_active(space);
#ifndef ZERO_HOST_TEST
	futex_invalidation_complete(&futex_batch);
#endif
#else
	(void)page_flags;
#endif
	paging_reclaim_batch_release(&reclaim);
	if(ret == 0) {
		device_claim_authority_t *claim = mapping->resource->claim;
		raw_spinlock_acquire(&claim->operation_lock);
		if(mapping->claim_node.next != &mapping->claim_node) {
			list_remove(&mapping->claim_node);
			list_init(&mapping->claim_node);
			claim->mapping_count--;
			kobject_put(&mapping->object);
		}
		raw_spinlock_release(&claim->operation_lock);
		(void)kobject_begin_close(&mapping->object);
		if(atomic_load(&claim->state, ATOMIC_ACQUIRE)
				== DEVICE_CLAIM_AUTHORITY_REVOKING)
			(void)device_claim_authority_revoke(claim, 1);
	}
	kobject_put(&mapping->object);
	return ret;
}

int device_claim_mmio_revoke_mappings(device_claim_authority_t *claim) {
	if(!claim) return -EINVAL;
	raw_spinlock_acquire(&claim->operation_lock);
	bool busy = claim->active_operations != 0;
	raw_spinlock_release(&claim->operation_lock);
	if(busy) return -EBUSY;
	while(1) {
		raw_spinlock_acquire(&claim->operation_lock);
		device_claim_mmio_mapping_t *mapping = list_empty(&claim->mappings) ? NULL
			: container_of(claim->mappings.next, device_claim_mmio_mapping_t,
				claim_node);
		if(mapping && !kobject_try_get(&mapping->object))
			panic("device claim MMIO: mapping registry lost reference");
		raw_spinlock_release(&claim->operation_lock);
		if(!mapping) return 0;
		int ret = unmap_mode(mapping, ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE,
			false, false);
		kobject_put(&mapping->object);
		if(ret != 0 && ret != -EKEYREVOKED) return ret;
	}
}

static void mapping_closed(void *context, int error) {
	(void)error;
	device_claim_mmio_mapping_t *mapping = context;
	mapping->last_unmap_error = unmap_mode(mapping,
		ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE, false, false);
}

int64_t device_claim_mmio_map(process_t *process,
		cap_handle_t resource_handle,
		const zero_experimental_device_mmio_map_request_t *request) {
	if(!process || !request) return -EINVAL;
	if(request->size != sizeof(*request)
			|| request->epoch != ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH
			|| request->flags != 0 || request->reserved != 0
			|| request->length == 0
			|| (request->resource_offset & MEM_4KMASK)
			|| (request->length & MEM_4KMASK)
			|| (request->target_virtual_address & MEM_4KMASK)
			|| (request->request_identity.low == 0
				&& request->request_identity.high == 0)
			|| request->mapping_flags
				!= ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_FIXED_NOREPLACE
			|| request->protections == 0
			|| (request->protections & ~ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_MASK)
			|| !(request->protections & ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_READ))
		return -EINVAL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, resource_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_MMIO_RESOURCE,
		ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP, &base);
	if(ret != 0) return ret;
	device_claim_mmio_resource_object_t *resource = container_of(base,
		device_claim_mmio_resource_object_t, object);
	device_claim_authority_t *claim = resource->claim;
	if(claim->owner_identity != process->address_space.identity
			|| atomic_load(&claim->state, ATOMIC_ACQUIRE)
				!= DEVICE_CLAIM_AUTHORITY_ACTIVE
			|| resource->lease_slot < 0
			|| (uint16_t)resource->lease_slot >= claim->mmio_lease_count
			|| !claim->mmio_leases[resource->lease_slot].lease.active)
		ret = -EKEYREVOKED;
	if(ret == 0) ret = physical_resource_registry_validate_claim(
		&claim->mmio_leases[resource->lease_slot].claim);
	if(ret == 0 && (request->resource_offset > resource->resource.granted_length
			|| request->length > resource->resource.granted_length
				- request->resource_offset)) ret = -ERANGE;
	if(ret == 0 && !address_space_user_range_allowed(
			request->target_virtual_address, request->length)) ret = -EINVAL;
	if(ret == 0) {
		device_claim_mmio_mapping_t *existing = NULL;
		raw_spinlock_acquire(&claim->operation_lock);
		for(list_node_t *node = claim->mappings.next;
				node != &claim->mappings; node = node->next) {
			device_claim_mmio_mapping_t *candidate = container_of(node,
				device_claim_mmio_mapping_t, claim_node);
			if(candidate->resource != resource
					|| memcmp(&candidate->request_identity,
						&request->request_identity,
						sizeof(request->request_identity)) != 0)
				continue;
			existing = candidate;
			if(!kobject_try_get(&existing->object)) existing = NULL;
			break;
		}
		raw_spinlock_release(&claim->operation_lock);
		if(existing) {
			bool exact = existing->resource_offset == request->resource_offset
				&& existing->length == request->length
				&& existing->vaddr == request->target_virtual_address
				&& existing->protections == request->protections
				&& existing->mapping_flags == request->mapping_flags;
			cap_handle_t existing_handle = atomic_load(&existing->handle,
				ATOMIC_ACQUIRE);
			kobject_put(&existing->object);
			kobject_put(base);
			if(!exact) return -EEXIST;
			if(existing_handle == CAP_HANDLE_INVALID) return -EINPROGRESS;
			kobject_t *verify = NULL;
			ret = capability_lookup(&process->capabilities, existing_handle,
				KOBJECT_TYPE_DEVICE_CLAIM_MMIO_MAPPING,
				ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_UNMAP, &verify);
			if(verify) kobject_put(verify);
			return ret == 0 ? (int64_t)existing_handle : ret;
		}
	}
	device_claim_mmio_mapping_t *mapping = ret == 0 ? mapping_take() : NULL;
	bool mapping_initialized = false;
	bool operation_started = false;
	if(ret == 0 && !mapping) ret = -ENOSPC;
	if(ret == 0 && !kobject_try_get(&resource->object)) ret = -EKEYREVOKED;
	if(ret == 0) {
		mapping->resource = resource;
		mapping->vaddr = request->target_virtual_address;
		mapping->length = request->length;
		mapping->protections = request->protections;
		mapping->mapping_flags = request->mapping_flags;
		mapping->request_identity = request->request_identity;
		mapping->resource_offset = request->resource_offset;
		mapping->handle = CAP_HANDLE_INVALID;
		if(resource->detail.physical_base > UINTPTR_MAX
				|| resource->resource.granted_offset
					> UINTPTR_MAX - resource->detail.physical_base
				|| request->resource_offset > UINTPTR_MAX
					- (resource->detail.physical_base
						+ resource->resource.granted_offset)) ret = -ERANGE;
		else mapping->paddr = resource->detail.physical_base
			+ request->resource_offset;
	}
	if(ret == 0) {
		list_init(&mapping->claim_node);
		address_space_mapping_init(&mapping->common, &process->address_space,
			mapping_retain, mapping_release_common, mapping_unmap_common);
		kobject_init(&mapping->object,
			KOBJECT_TYPE_DEVICE_CLAIM_MMIO_MAPPING,
			mapping_release);
		mapping_initialized = true;
		capability_dependency_init(&mapping->close_dependency);
		raw_spinlock_acquire(&claim->operation_lock);
		if(atomic_load(&claim->state, ATOMIC_ACQUIRE)
				!= DEVICE_CLAIM_AUTHORITY_ACTIVE) ret = -EKEYREVOKED;
		else if(claim->mapping_count >= DEVICE_CLAIM_MMIO_MAPPING_MAX)
			ret = -ENOSPC;
		else {
			for(list_node_t *node = claim->mappings.next;
					node != &claim->mappings; node = node->next) {
				device_claim_mmio_mapping_t *candidate = container_of(node,
					device_claim_mmio_mapping_t, claim_node);
				if(candidate->resource == resource
						&& memcmp(&candidate->request_identity,
							&request->request_identity,
							sizeof(request->request_identity)) == 0) {
					ret = -EINPROGRESS;
					break;
				}
			}
			if(ret == 0) {
				claim->active_operations++;
				operation_started = true;
				claim->mapping_count++;
				kobject_try_get(&mapping->object);
				list_append(&claim->mappings, &mapping->claim_node);
			}
		}
		raw_spinlock_release(&claim->operation_lock);
	}
	cap_handle_t handle = CAP_HANDLE_INVALID;
	capability_publication_transaction_t publication;
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	capability_publication_init(&publication);
#ifndef ZERO_HOST_TEST
	bool reserved = ret == 0
		&& address_space_try_reserve_operation(&process->address_space);
	if(ret == 0 && !reserved) ret = -EOBJCLOSED;
	if(ret == 0) address_space_exclude_user_return(&process->address_space);
#else
	bool reserved = ret == 0;
	(void)reserved;
#endif
	if(ret == 0) ret = capability_publication_add_dependent_install(&publication,
		&process->capabilities, &mapping->object,
		ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_MASK, 0,
		&mapping->close_dependency, mapping_closed, mapping);
	if(ret == 0) ret = capability_publication_prepare(&publication,
		installs, futures);
	if(ret == 0) handle = installs[0];
#ifndef ZERO_HOST_TEST
	irq_flags_t page_flags = ret == 0
		? ranked_spinlock_acquire(&process->address_space.page_table_lock) : 0;
#else
	irq_flags_t page_flags = 0;
#endif
	paging_reclaim_batch_t map_reclaim;
	paging_reclaim_batch_init(&map_reclaim);
	size_t map_mutated_length = 0;
	if(ret == 0) ret = map_pages(&process->address_space, mapping->vaddr,
		mapping->paddr, mapping->length,
		(request->protections & ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_WRITE) != 0,
		&map_reclaim, &map_mutated_length);
	if(ret == 0) {
		mapping->mapped = true;
		address_space_mapping_publish_locked(&mapping->common);
	}
#ifndef ZERO_HOST_TEST
	if(reserved) ranked_spinlock_release(&process->address_space.page_table_lock,
		page_flags);
	for(size_t offset = 0; offset < map_mutated_length; offset += MEM_4K)
		paging_flush_tlb(process->address_space.pgd, mapping->vaddr + offset);
#else
	(void)page_flags;
#endif
	paging_reclaim_batch_release(&map_reclaim);
	mapping_publication_t handle_publication = {
		.mapping = mapping,
		.handle = handle,
	};
	if(ret == 0) ret = capability_publication_commit(&publication,
		mapping_publish_handle, &handle_publication);
	if(ret != 0 && mapping && mapping->mapped) {
		int rollback = unmap_mode(mapping, ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE,
			reserved, reserved);
		if(rollback != 0)
			panic("device claim MMIO: publication rollback failed");
	}
	else if(ret != 0 && mapping && mapping->resource)
		mapping_remove_claim_registry(mapping);
	if(ret != 0)
		capability_publication_abort(&publication, ret < 0 ? ret : -EIO);
#ifndef ZERO_HOST_TEST
	if(reserved) {
		address_space_allow_user_return(&process->address_space);
		address_space_release_active(&process->address_space);
	}
#endif
	if(operation_started) {
		raw_spinlock_acquire(&claim->operation_lock);
		if(claim->active_operations == 0)
			panic("device claim MMIO: operation gate underflow");
		claim->active_operations--;
		raw_spinlock_release(&claim->operation_lock);
		if(atomic_load(&claim->state, ATOMIC_ACQUIRE)
				== DEVICE_CLAIM_AUTHORITY_REVOKING)
			(void)device_claim_authority_revoke(claim, 1);
	}
	if(mapping_initialized) kobject_put(&mapping->object);
	else if(mapping) mapping_pool_release(mapping->pool_slot);
	if(base) kobject_put(base);
	return ret == 0 ? (int64_t)handle : ret;
}

int64_t device_claim_mmio_map_syscall(process_t *process,
		cap_handle_t resource_handle, uintptr_t user_request) {
	zero_experimental_device_mmio_map_request_t request;
	int ret = syscall_descriptor_copy_fixed_version(user_request, &request,
		sizeof(request), ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH, 0);
	return ret == 0 ? device_claim_mmio_map(process, resource_handle, &request)
		: ret;
}

int64_t device_claim_mmio_unmap_syscall(process_t *process,
		cap_handle_t mapping_handle) {
	capability_detach_t detach;
	int ret = capability_consume(&process->capabilities, mapping_handle,
		KOBJECT_TYPE_DEVICE_CLAIM_MMIO_MAPPING,
		ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_UNMAP, NULL, &detach);
	if(ret == 0) {
		device_claim_mmio_mapping_t *mapping = container_of(detach.object,
			device_claim_mmio_mapping_t, object);
		ret = mapping->last_unmap_error;
		capability_detach_release(&detach);
	}
	return ret;
}
