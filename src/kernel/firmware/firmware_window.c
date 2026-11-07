#include <kernel/firmware_window.h>

#include <kernel/address_space_mapping.h>
#include <kernel/panic.h>
#include <kernel/paging.h>

#include <utils/atomic.h>
#include <utils/memutils.h>

#define FIRMWARE_WINDOW_POOL_CAPACITY 4U

static firmware_window_t window_pool[FIRMWARE_WINDOW_POOL_CAPACITY];
static uint32_t window_pool_used[FIRMWARE_WINDOW_POOL_CAPACITY];

static firmware_window_t *firmware_window_pool_take(void) {
	for(uint32_t i = 0; i < FIRMWARE_WINDOW_POOL_CAPACITY; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&window_pool_used[i], &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) continue;
		firmware_window_t *window = &window_pool[i];
		memset(window, 0, sizeof(*window));
		return window;
	}
	return NULL;
}

static void firmware_window_pool_release(firmware_window_t *window) {
	for(uint32_t i = 0; i < FIRMWARE_WINDOW_POOL_CAPACITY; i++) {
		if(window != &window_pool[i]) continue;
		uint32_t expected = 1;
		if(!atomic_compare_exchange_strong(&window_pool_used[i], &expected, 0,
			ATOMIC_RELEASE, ATOMIC_RELAXED))
			panic("firmware window: pool release mismatch");
		return;
	}
	panic("firmware window: foreign release");
}

static void firmware_window_release(kobject_t *base) {
	firmware_window_pool_release((firmware_window_t *)base);
}

static int firmware_window_alloc(const firmware_memory_region_t *regions,
		size_t count, firmware_window_t **out_window) {
	if(!out_window || !regions || count == 0
			|| count > FIRMWARE_WINDOW_MAX_REGIONS)
		return -EINVAL;
	*out_window = NULL;
	firmware_window_t *window = firmware_window_pool_take();
	if(!window) return -ENOSPC;
	kobject_init(&window->object, KOBJECT_TYPE_FIRMWARE_WINDOW,
		firmware_window_release);
	memcpy(window->regions, regions, count * sizeof(*regions));
	window->region_count = count;
	*out_window = window;
	return 0;
}

int firmware_window_create_from_ledger(firmware_window_t **out_window) {
	if(!out_window) return -EINVAL;
	if(!firmware_memory_ledger_complete())
		return -ENODEV;
	size_t count = firmware_memory_region_count();
	if(count == 0) return -ENODEV;
	firmware_memory_region_t regions[FIRMWARE_WINDOW_MAX_REGIONS];
	for(size_t i = 0; i < count; i++) {
		const firmware_memory_region_t *region = firmware_memory_region_at(i);
		if(!region) return -ENODEV;
		regions[i] = *region;
	}
	return firmware_window_alloc(regions, count, out_window);
}

int firmware_window_validate_map(firmware_window_t *window, size_t region_index,
		uint64_t offset, uint64_t length, uintptr_t vaddr) {
	if(!window || window->object.lifecycle != KOBJECT_LIVE)
		return -EOBJCLOSED;
	if(region_index >= window->region_count || length == 0
			|| (offset & MEM_4KMASK) || (length & MEM_4KMASK)
			|| (vaddr & MEM_4KMASK))
		return -EINVAL;
	const firmware_memory_region_t *region = &window->regions[region_index];
	if(region->page_count > (UINT64_MAX >> MEM_4KSHIFT))
		return -EOVERFLOW;
	uint64_t region_bytes = region->page_count << MEM_4KSHIFT;
	if(offset > region_bytes || length > region_bytes - offset)
		return -ERANGE;
	if(vaddr < USER_VADDR_MIN || vaddr > USER_VADDR_MAX
			|| length > USER_VADDR_MAX - vaddr)
		return -ERANGE;
	return 0;
}

size_t firmware_window_region_count(const firmware_window_t *window) {
	return window ? window->region_count : 0;
}

typedef struct firmware_window_mapping {
	kobject_t object;
	address_space_mapping_t common;
	firmware_window_t *window;
	address_space_t *address_space;
	uintptr_t vaddr;
	size_t length;
	bool mapped;
	bool operation_held;
	uint8_t pool_slot;
} firmware_window_mapping_t;

static firmware_window_mapping_t mapping_pool[
	FIRMWARE_WINDOW_MAPPING_POOL_CAPACITY];
static uint32_t mapping_pool_used[FIRMWARE_WINDOW_MAPPING_POOL_CAPACITY];

static firmware_window_mapping_t *mapping_pool_take(void) {
	for(uint32_t i = 0; i < FIRMWARE_WINDOW_MAPPING_POOL_CAPACITY; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&mapping_pool_used[i], &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) continue;
		firmware_window_mapping_t *mapping = &mapping_pool[i];
		memset(mapping, 0, sizeof(*mapping));
		mapping->pool_slot = (uint8_t)i;
		return mapping;
	}
	return NULL;
}

static void mapping_pool_release(uint8_t slot) {
	if(slot >= FIRMWARE_WINDOW_MAPPING_POOL_CAPACITY) panic(
		"firmware window: mapping slot out of range");
	uint32_t expected = 1;
	if(!atomic_compare_exchange_strong(&mapping_pool_used[slot], &expected, 0,
		ATOMIC_RELEASE, ATOMIC_RELAXED))
		panic("firmware window: mapping pool release mismatch");
}

static bool mapping_retain(address_space_mapping_t *common) {
	return kobject_try_get(&container_of(common, firmware_window_mapping_t,
		common)->object);
}

static void mapping_release_common(address_space_mapping_t *common) {
	kobject_put(&container_of(common, firmware_window_mapping_t, common)->object);
}

static void mapping_release(kobject_t *base) {
	firmware_window_mapping_t *mapping = container_of(base,
		firmware_window_mapping_t, object);
	if(mapping->mapped) panic("firmware window: releasing mapped object");
	if(mapping->window) kobject_put(&mapping->window->object);
	mapping_pool_release(mapping->pool_slot);
}

static int mapping_unmap(firmware_window_mapping_t *mapping) {
	if(!mapping || !kobject_try_get(&mapping->object)) return -EKEYREVOKED;
	if(!mapping->mapped) {
		kobject_put(&mapping->object);
		return -EKEYREVOKED;
	}
	address_space_t *space = mapping->address_space;
	irq_flags_t flags = ranked_spinlock_acquire(&space->page_table_lock);
	paging_reclaim_batch_t reclaim;
	paging_reclaim_batch_init(&reclaim);
	int ret = 0;
	for(size_t offset = 0; offset < mapping->length; offset += MEM_4K) {
		int page_ret = paging_unmap_unlocked(space->pgd,
			mapping->vaddr + offset, &reclaim);
		if(page_ret != 0 && page_ret != -ENOENT && ret == 0) ret = page_ret;
	}
	if(ret == 0) {
		mapping->mapped = false;
		address_space_mapping_remove_locked(&mapping->common);
	}
	ranked_spinlock_release(&space->page_table_lock, flags);
	if(ret == 0) {
		for(size_t offset = 0; offset < mapping->length; offset += MEM_4K)
			paging_flush_tlb(space->pgd, mapping->vaddr + offset);
		if(mapping->operation_held) {
			mapping->operation_held = false;
			address_space_release_active(space);
		}
	}
	paging_reclaim_batch_release(&reclaim);
	kobject_put(&mapping->object);
	return ret;
}

static int mapping_unmap_common(address_space_mapping_t *common,
		address_space_mapping_unmap_mode_t mode) {
	(void)mode;
	int ret = mapping_unmap(container_of(common, firmware_window_mapping_t,
		common));
	return ret == -EKEYREVOKED ? ADDRESS_SPACE_MAPPING_UNMAP_STALE : ret;
}

int firmware_window_map(firmware_window_t *window, address_space_t *address_space,
		size_t region_index, uint64_t offset, uint64_t length,
		uintptr_t vaddr) {
	int ret = firmware_window_validate_map(window, region_index, offset,
		length, vaddr);
	if(ret != 0) return ret;
	if(!address_space || !address_space_try_reserve_operation(address_space))
		return -EOBJCLOSED;
	firmware_window_mapping_t *mapping = mapping_pool_take();
	if(!mapping) {
		address_space_release_active(address_space);
		return -ENOSPC;
	}
	kobject_init(&mapping->object, KOBJECT_TYPE_INTERNAL_FIRMWARE_WINDOW_MAPPING,
		mapping_release);
	mapping->address_space = address_space;
	mapping->vaddr = vaddr;
	mapping->length = length;
	mapping->operation_held = true;
	if(!kobject_try_get(&window->object)) {
		ret = -EOBJCLOSED;
		goto fail;
	}
	mapping->window = window;
	address_space_mapping_init(&mapping->common, address_space, mapping_retain,
		mapping_release_common, mapping_unmap_common);
	const firmware_memory_region_t *region = &window->regions[region_index];
	uintptr_t physical = region->physical_start + (uintptr_t)offset;
	irq_flags_t flags = ranked_spinlock_acquire(&address_space->page_table_lock);
	size_t mapped = 0;
	for(; mapped < length; mapped += MEM_4K) {
		ret = paging_map_noreplace_unlocked(address_space->pgd,
			vaddr + mapped, physical + mapped, PAGE_US | PAGE_NX);
		if(ret != 0) break;
	}
	if(ret != 0) {
		paging_reclaim_batch_t reclaim;
		paging_reclaim_batch_init(&reclaim);
		while(mapped != 0) {
			mapped -= MEM_4K;
			int rollback = paging_unmap_unlocked(address_space->pgd,
				vaddr + mapped, &reclaim);
			if(rollback != 0 && rollback != -ENOENT)
				panic("firmware window: rollback failed");
		}
		ranked_spinlock_release(&address_space->page_table_lock, flags);
		paging_reclaim_batch_release(&reclaim);
		goto fail;
	}
	mapping->mapped = true;
	address_space_mapping_publish_locked(&mapping->common);
	ranked_spinlock_release(&address_space->page_table_lock, flags);
	for(size_t page = 0; page < length; page += MEM_4K)
		paging_flush_tlb(address_space->pgd, vaddr + page);
	kobject_put(&mapping->object);
	return 0;

fail:
	if(mapping->operation_held) {
		mapping->operation_held = false;
		address_space_release_active(address_space);
	}
	kobject_put(&mapping->object);
	return ret;
}

int firmware_window_unmap(firmware_window_t *window,
		address_space_t *address_space, uintptr_t vaddr, uint64_t length) {
	if(!window || !address_space || (vaddr & MEM_4KMASK)
			|| (length & MEM_4KMASK) || length == 0)
		return -EINVAL;
	for(size_t i = 0; i < FIRMWARE_WINDOW_MAPPING_POOL_CAPACITY; i++) {
		firmware_window_mapping_t *mapping = &mapping_pool[i];
		if(!atomic_load(&mapping_pool_used[i], ATOMIC_ACQUIRE))
			continue;
		if(atomic_load(&mapping->object.strong_refs, ATOMIC_RELAXED) == 0)
			continue;
		if(mapping->window != window || mapping->address_space != address_space
				|| mapping->vaddr != vaddr || mapping->length != length)
			continue;
		return mapping_unmap(mapping);
	}
	return -ENOENT;
}

const firmware_memory_region_t *firmware_window_region_at(
		const firmware_window_t *window, size_t index) {
	if(!window || index >= window->region_count) return NULL;
	return &window->regions[index];
}

#ifdef ZERO_HOST_TEST
int firmware_window_create_for_test(const firmware_memory_region_t *regions,
		size_t count, firmware_window_t **out_window) {
	return firmware_window_alloc(regions, count, out_window);
}
#endif
