#include <kernel/synthetic_device.h>
#include <kernel/device_test_backend.h>

#include "device_authority_internal.h"

#include <kernel/address_space_mapping.h>
#include <kernel/futex.h>
#include <kernel/paging.h>
#include <kernel/process.h>
#include <kernel/syscall_descriptor.h>

#include <mm/kmalloc.h>

#include <utils/atomic.h>
#include <utils/debug.h>
#include <utils/memutils.h>

struct device_mmio_mapping {
	kobject_t object;
	address_space_mapping_t common;
	synthetic_device_resource_t *resource;
	uintptr_t paddr;
	uintptr_t vaddr;
	size_t length;
	uint32_t protections;
	list_node_t claim_node;
	bool mapped;
};

static void *synthetic_allocate(size_t size) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(backend->allocate && backend->free) return backend->allocate(size);
#endif
	return kmalloc(size, 0);
}

static void synthetic_free(void *allocation) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(backend->allocate && backend->free) {
		backend->free(allocation);
		return;
	}
#endif
	kfree(allocation);
}

static bool synthetic_address_space_reserve(address_space_t *address_space) {
#ifdef ZERO_HOST_TEST
	return address_space && address_space_state_load(address_space)
		== ADDRESS_SPACE_ACTIVE;
#else
	return address_space_try_reserve_operation(address_space);
#endif
}

static void synthetic_address_space_release(address_space_t *address_space) {
#ifdef ZERO_HOST_TEST
	(void)address_space;
#else
	address_space_release_active(address_space);
#endif
}

static void synthetic_exclude_user_return(address_space_t *address_space) {
#ifdef ZERO_HOST_TEST
	(void)address_space;
#else
	address_space_exclude_user_return(address_space);
#endif
}

static void synthetic_allow_user_return(address_space_t *address_space) {
#ifdef ZERO_HOST_TEST
	(void)address_space;
#else
	address_space_allow_user_return(address_space);
#endif
}

static irq_flags_t synthetic_page_table_lock(address_space_t *address_space) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&address_space->page_table_lock.raw);
	return 0;
#else
	return ranked_spinlock_acquire(&address_space->page_table_lock);
#endif
}

static void synthetic_page_table_unlock(address_space_t *address_space,
		irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&address_space->page_table_lock.raw);
#else
	ranked_spinlock_release(&address_space->page_table_lock, flags);
#endif
}

static int synthetic_mmio_map_physical(address_space_t *address_space,
		uintptr_t vaddr, uintptr_t paddr, size_t length, bool writable,
		paging_reclaim_batch_t *reclaim, size_t *out_mutated_length) {
	*out_mutated_length = 0;
#ifdef ZERO_HOST_TEST
	(void)reclaim;
	const device_test_backend_t *backend = device_test_backend_get();
	int ret = backend->map_physical
		? backend->map_physical(address_space, vaddr, paddr, length, writable)
		: -ENOTSUP;
	if(ret == 0) *out_mutated_length = length;
	return ret;
#else
	size_t mapped = 0;
	for(; mapped < length; mapped += MEM_4K) {
		int ret = paging_map_user_physical_uc_nx_unlocked(address_space->pgd,
			vaddr + mapped, paddr + mapped, writable);
		if(ret == 0) continue;
		*out_mutated_length = mapped;
		while(mapped > 0) {
			mapped -= MEM_4K;
			(void)paging_unmap_unlocked(address_space->pgd, vaddr + mapped,
				reclaim);
		}
		return ret;
	}
	*out_mutated_length = length;
	return 0;
#endif
}

static int synthetic_mmio_unmap_physical(address_space_t *address_space,
		uintptr_t vaddr, size_t length, paging_reclaim_batch_t *reclaim) {
#ifdef ZERO_HOST_TEST
	(void)reclaim;
	const device_test_backend_t *backend = device_test_backend_get();
	if(backend->unmap_physical)
		return backend->unmap_physical(address_space, vaddr, length);
	return -ENOTSUP;
#else
	for(size_t offset = 0; offset < length; offset += MEM_4K) {
		int ret = paging_unmap_unlocked(address_space->pgd, vaddr + offset,
			reclaim);
		if(ret != 0) return ret;
	}
	return 0;
#endif
}

static int synthetic_device_mmio_unmap_mode(synthetic_device_mapping_t *mapping,
	address_space_mapping_unmap_mode_t mode, bool operation_held);

static void synthetic_mmio_operation_end(synthetic_device_claim_t *claim) {
	bool queue_cleanup = false;
	irq_flags_t flags = synthetic_lock();
	if(claim->mmio_operations == 0)
		panic("synthetic device: MMIO operation gate underflow");
	claim->mmio_operations--;
	if(claim->mmio_operations == 0 && claim->revoking) queue_cleanup = true;
	synthetic_unlock(flags);
	if(queue_cleanup && !device_authority_claim_queue_cleanup(claim))
		panic("synthetic device: drained MMIO cleanup debt lost claim");
}

static bool synthetic_device_mapping_retain_common(
		address_space_mapping_t *common) {
	return kobject_try_get(&container_of(common, synthetic_device_mapping_t,
		common)->object);
}

static void synthetic_device_mapping_release_common(
		address_space_mapping_t *common) {
	kobject_put(&container_of(common, synthetic_device_mapping_t, common)->object);
}

static int synthetic_device_mmio_unmap_common(address_space_mapping_t *common,
		address_space_mapping_unmap_mode_t mode) {
	int ret = synthetic_device_mmio_unmap_mode(container_of(common,
		synthetic_device_mapping_t, common), mode, false);
	return ret == -EKEYREVOKED ? ADDRESS_SPACE_MAPPING_UNMAP_STALE : ret;
}

static void synthetic_device_mapping_release(kobject_t *base) {
	synthetic_device_mapping_t *mapping = container_of(base,
		synthetic_device_mapping_t, object);
	if(mapping->mapped) panic("synthetic device: releasing live MMIO mapping");
	kobject_put(&mapping->resource->object);
	synthetic_free(mapping);
}

int device_mmio_map(process_t *process,
		synthetic_device_resource_t *resource, uintptr_t resource_offset,
		size_t length, uintptr_t vaddr, uint32_t protections, uint64_t rights,
		uint32_t capability_flags, cap_handle_t *out_handle) {
	if(!process || !resource || !out_handle || length == 0
			|| (resource_offset & MEM_4KMASK) || (length & MEM_4KMASK)
			|| (vaddr & MEM_4KMASK)
			|| protections == 0 || (protections & ~DEVICE_MMIO_PROT_MASK)
			|| !(protections & DEVICE_MMIO_PROT_READ)
			|| rights != CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL
			|| (capability_flags & ~CAP_ENTRY_FLAGS_MASK)
			|| !address_space_user_range_allowed(vaddr, length)) return -EINVAL;
	if(resource->claim->owner != process) return -EPIPE;
	const device_v1_resource_descriptor_t *descriptor = &resource->authority.resource;
	if(descriptor->type != DEVICE_V1_RESOURCE_MMIO) return -ENOTSUP;
	if(!(descriptor->rights & DEVICE_V1_RESOURCE_RIGHT_READ)
			|| ((protections & DEVICE_MMIO_PROT_WRITE)
				&& !(descriptor->rights & DEVICE_V1_RESOURCE_RIGHT_WRITE)))
		return -EPERM;
	int registry = physical_resource_registry_validate_claim(
		&resource->physical_claim);
	if(registry != 0) return registry;
	const physical_resource_publication_t *publication =
		&resource->physical_claim.publication;
	if(publication->flags & PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE) {
#ifndef QEMU_INTEGRATION_TEST
#ifndef ZERO_HOST_TEST
		return -EPERM;
#endif
#endif
	}
	if((resource_offset & (publication->page_granularity - 1))
			|| (length & (publication->page_granularity - 1))
			|| resource_offset > descriptor->length
			|| length > descriptor->length - resource_offset
			|| descriptor->base < publication->physical_base
			|| descriptor->base - publication->physical_base
				> publication->length
			|| descriptor->length > publication->length
				- (descriptor->base - publication->physical_base)
			|| descriptor->base - publication->physical_base
				> UINTPTR_MAX - publication->physical_base
			|| publication->physical_base
				+ (descriptor->base - publication->physical_base)
				> UINTPTR_MAX - resource_offset)
		return -ERANGE;
	*out_handle = CAP_HANDLE_INVALID;
	if(!synthetic_address_space_reserve(&process->address_space)) return -EPIPE;
	synthetic_device_mapping_t *mapping = synthetic_allocate(sizeof(*mapping));
	if(!mapping) {
		synthetic_address_space_release(&process->address_space);
		return -ENOMEM;
	}
	memset(mapping, 0, sizeof(*mapping));
	list_init(&mapping->claim_node);
	address_space_mapping_init(&mapping->common, &process->address_space,
		synthetic_device_mapping_retain_common,
		synthetic_device_mapping_release_common,
		synthetic_device_mmio_unmap_common);
	kobject_init(&mapping->object, KOBJECT_TYPE_DEVICE_MMIO_MAPPING,
		synthetic_device_mapping_release);
	if(!kobject_try_get(&resource->object)) {
		atomic_store(&mapping->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
		kobject_put(&mapping->object);
		synthetic_address_space_release(&process->address_space);
		return -EKEYREVOKED;
	}
	mapping->resource = resource;
	mapping->paddr = publication->physical_base
		+ (descriptor->base - publication->physical_base) + resource_offset;
	mapping->vaddr = vaddr;
	mapping->length = length;
	mapping->protections = protections;
	synthetic_exclude_user_return(&process->address_space);
	irq_flags_t adapter_flags = synthetic_lock();
	bool active = device_authority_resource_active_locked(resource);
	if(active && resource->claim->mmio_operations == UINT32_MAX)
		panic("synthetic device: MMIO operation gate overflow");
	if(active) resource->claim->mmio_operations++;
	if(active && !kobject_try_get(&mapping->object))
		panic("synthetic device: failed to retain mapping registry reference");
	if(active) list_append(&resource->claim->mappings, &mapping->claim_node);
	synthetic_unlock(adapter_flags);
	bool operation_started = active;
	int ret = active ? 0 : -EKEYREVOKED;
	irq_flags_t page_flags = synthetic_page_table_lock(&process->address_space);
	paging_reclaim_batch_t map_reclaim;
	paging_reclaim_batch_init(&map_reclaim);
	size_t map_mutated_length = 0;
	if(ret == 0) ret = synthetic_mmio_map_physical(&process->address_space,
		vaddr, mapping->paddr, length,
		(protections & DEVICE_MMIO_PROT_WRITE) != 0, &map_reclaim,
		&map_mutated_length);
	if(ret == 0) {
		mapping->mapped = true;
		address_space_mapping_publish_locked(&mapping->common);
	}
	synthetic_page_table_unlock(&process->address_space, page_flags);
	for(size_t offset = 0; offset < map_mutated_length; offset += MEM_4K)
		paging_flush_tlb(process->address_space.pgd, vaddr + offset);
	paging_reclaim_batch_release(&map_reclaim);
	if(ret == 0) {
		ret = capability_install(&process->capabilities, &mapping->object,
			rights, capability_flags, out_handle);
	}
	if(ret == 0) {
		adapter_flags = synthetic_lock();
		active = device_authority_resource_active_locked(resource);
		synthetic_unlock(adapter_flags);
		if(!active) {
			if(capability_close(&process->capabilities, *out_handle) != 0)
				panic("synthetic device: failed to close revoked MMIO capability");
			*out_handle = CAP_HANDLE_INVALID;
			ret = -EKEYREVOKED;
		}
	}
	bool drop_registry_reference = false;
	if(ret != 0 && !mapping->mapped && active) {
		adapter_flags = synthetic_lock();
		if(mapping->claim_node.next != &mapping->claim_node) {
			list_remove(&mapping->claim_node);
			list_init(&mapping->claim_node);
			drop_registry_reference = true;
		}
		synthetic_unlock(adapter_flags);
	}
	if(drop_registry_reference) kobject_put(&mapping->object);
	if(ret != 0 && mapping->mapped) {
		int rollback = synthetic_device_mmio_unmap_mode(mapping,
			ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE, true);
		if(rollback != 0)
			panic("synthetic device: MMIO map rollback failed status=%d", rollback);
	}
	synthetic_allow_user_return(&process->address_space);
	synthetic_address_space_release(&process->address_space);
	if(operation_started) synthetic_mmio_operation_end(resource->claim);
	kobject_put(&mapping->object);
	return ret;
}

static int synthetic_device_mmio_unmap_mode(synthetic_device_mapping_t *mapping,
		address_space_mapping_unmap_mode_t mode, bool operation_held) {
	if(!mapping) return -EINVAL;
	if(!kobject_try_get(&mapping->object)) return -EKEYREVOKED;
	address_space_t *address_space = mapping->common.address_space;
	bool active_mode = mode == ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE;
	bool reserved = active_mode && (operation_held
		|| synthetic_address_space_reserve(address_space));
	if(active_mode && !reserved && !mapping->resource->claim->revoking) {
		kobject_put(&mapping->object);
		return -EPIPE;
	}
	if(active_mode && !operation_held) synthetic_exclude_user_return(address_space);
	irq_flags_t page_flags = synthetic_page_table_lock(address_space);
	if(!mapping->mapped) {
		synthetic_page_table_unlock(address_space, page_flags);
		if(active_mode && !operation_held) synthetic_allow_user_return(address_space);
		if(reserved && !operation_held)
			synthetic_address_space_release(address_space);
		kobject_put(&mapping->object);
		return -EKEYREVOKED;
	}
	futex_invalidation_batch_t futex_batch;
	futex_invalidation_batch_init(&futex_batch);
#ifndef ZERO_HOST_TEST
	futex_address_space_invalidate_locked(address_space, mapping->vaddr,
		mapping->length, WAIT_RESULT_UNMAPPED, &futex_batch);
#endif
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	int ret = synthetic_mmio_unmap_physical(address_space, mapping->vaddr,
		mapping->length, &reclaim);
	if(ret == 0) {
		mapping->mapped = false;
		address_space_mapping_remove_locked(&mapping->common);
	}
	synthetic_page_table_unlock(address_space, page_flags);
#ifndef ZERO_HOST_TEST
	futex_invalidation_complete(&futex_batch);
#endif
	if(ret == 0 && active_mode)
		for(size_t offset = 0; offset < mapping->length; offset += MEM_4K)
			paging_flush_tlb(address_space->pgd, mapping->vaddr + offset);
	paging_reclaim_batch_release(&reclaim);
	if(ret == 0) {
		bool drop_registry_reference = false;
		irq_flags_t adapter_flags = synthetic_lock();
		if(mapping->claim_node.next != &mapping->claim_node) {
			list_remove(&mapping->claim_node);
			list_init(&mapping->claim_node);
			drop_registry_reference = true;
		}
		synthetic_unlock(adapter_flags);
		if(drop_registry_reference) kobject_put(&mapping->object);
		(void)kobject_begin_close(&mapping->object);
	}
	if(active_mode && !operation_held) synthetic_allow_user_return(address_space);
	if(reserved && !operation_held) synthetic_address_space_release(address_space);
	kobject_put(&mapping->object);
	return ret;
}

int device_authority_mmio_revoke_mappings(synthetic_device_claim_t *claim) {
	while(1) {
		irq_flags_t flags = synthetic_lock();
		synthetic_device_mapping_t *mapping = list_empty(&claim->mappings) ? NULL
			: container_of(claim->mappings.next, synthetic_device_mapping_t,
				claim_node);
		if(mapping && !kobject_try_get(&mapping->object))
			panic("synthetic device: mapping registry lost reference");
		synthetic_unlock(flags);
		if(!mapping) break;
		int ret = synthetic_device_mmio_unmap_mode(mapping,
			ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE, false);
		kobject_put(&mapping->object);
		if(ret != 0 && ret != -EKEYREVOKED) return ret;
	}
	return 0;
}

int device_mmio_unmap(synthetic_device_mapping_t *mapping) {
	return synthetic_device_mmio_unmap_mode(mapping,
		ADDRESS_SPACE_MAPPING_UNMAP_ACTIVE, false);
}

static int synthetic_mmio_resource_lookup(process_t *process,
		cap_handle_t handle, uint64_t rights,
		synthetic_device_resource_t **out_resource) {
	*out_resource = NULL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_DEVICE_MMIO_RESOURCE, rights, &base);
	if(ret == 0) *out_resource = container_of(base,
		synthetic_device_resource_t, object);
	return ret;
}

int64_t device_mmio_map_syscall(process_t *process,
		cap_handle_t handle, uintptr_t user_descriptor) {
	syscall_device_mmio_map_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_DEVICE_MMIO_MAP_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0) return -EINVAL;
	synthetic_device_resource_t *resource = NULL;
	ret = synthetic_mmio_resource_lookup(process, handle,
		CAP_RIGHT_DEVICE_MMIO_MAP, &resource);
	cap_handle_t mapping = CAP_HANDLE_INVALID;
	if(ret == 0) ret = device_mmio_map(process, resource,
		descriptor.resource_offset, descriptor.length, descriptor.vaddr,
		descriptor.protections, descriptor.rights,
		descriptor.capability_flags, &mapping);
	if(resource) kobject_put(&resource->object);
	return ret == 0 ? (int64_t)mapping : ret;
}

int device_mmio_unmap_syscall(process_t *process, cap_handle_t handle) {
	capability_detach_t detach;
	int ret = capability_consume(&process->capabilities, handle,
		KOBJECT_TYPE_DEVICE_MMIO_MAPPING, CAP_RIGHT_DEVICE_MMIO_UNMAP,
		NULL, &detach);
	if(ret == 0) {
		ret = device_mmio_unmap(container_of(detach.object,
			synthetic_device_mapping_t, object));
		capability_detach_release(&detach);
	}
	return ret;
}
