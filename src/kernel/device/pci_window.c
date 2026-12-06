#include <kernel/pci_window.h>

#include <kernel/address_space_mapping.h>
#include <kernel/panic.h>
#include <kernel/paging.h>

#include <acpi/table.h>

#include <zero/errno.h>

#include <kernel/panic.h>

#include <utils/atomic.h>
#include <utils/memutils.h>

#define PCI_WINDOW_BUS_BYTES (UINT64_C(1) << 20)
#define PCI_WINDOW_POOL_CAPACITY 8U

static pci_window_t window_pool[PCI_WINDOW_POOL_CAPACITY];
static uint32_t window_pool_used[PCI_WINDOW_POOL_CAPACITY];

static pci_window_t *window_pool_take(void) {
	for(uint32_t i = 0; i < PCI_WINDOW_POOL_CAPACITY; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&window_pool_used[i], &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) continue;
		pci_window_t *window = &window_pool[i];
		memset(window, 0, sizeof(*window));
		return window;
	}
	return NULL;
}

static void window_pool_release(pci_window_t *window) {
	for(uint32_t i = 0; i < PCI_WINDOW_POOL_CAPACITY; i++) {
		if(window != &window_pool[i]) continue;
		uint32_t expected = 1;
		if(!atomic_compare_exchange_strong(&window_pool_used[i], &expected, 0,
			ATOMIC_RELEASE, ATOMIC_RELAXED))
			panic("pci window: pool release mismatch");
		return;
	}
	panic("pci window: release outside pool");
}

static int mapping_unmap_window(pci_window_t *window);

static void pci_window_close_wake(void *context, int error) {
	(void)error;
	pci_window_t *window = context;
	if(mapping_unmap_window(window) != 0)
		panic("pci window: close-wake left a mapping");
}

static void pci_window_authority_wake(void *context, int error) {
	(void)error;
	pci_window_t *window = context;
	if(window->owner_table && window->window_handle != CAP_HANDLE_INVALID)
		(void)capability_close(window->owner_table, window->window_handle);
}

static void pci_window_release(kobject_t *base) {
	pci_window_t *window = container_of(base, pci_window_t, object);
	if(mapping_unmap_window(window) != 0)
		panic("pci window: close left a mapping");
	(void)capability_dependency_try_detach(&window->authority_dependency);
	(void)capability_dependency_try_detach(&window->close_dependency);
	capability_authority_ref_release(&window->close_authority);
	window_pool_release(window);
}

static bool region_valid(const pci_window_region_t *region) {
	if(!region || region->end_bus < region->start_bus)
		return false;
	uint64_t buses = (uint64_t)region->end_bus - region->start_bus + 1;
	if(buses > UINT64_MAX / PCI_WINDOW_BUS_BYTES)
		return false;
	uint64_t length = buses * PCI_WINDOW_BUS_BYTES;
	if(region->length != length || !length
			|| (region->physical_start & (MEM_4K - 1)))
		return false;
	if(region->physical_start > UINT64_MAX - length)
		return false;
	return true;
}

static bool regions_overlap(const pci_window_region_t *left,
		const pci_window_region_t *right) {
	if(left->segment != right->segment) return false;
	uint64_t left_end = left->physical_start + left->length;
	uint64_t right_end = right->physical_start + right->length;
	return left->physical_start < right_end && right->physical_start < left_end;
}

int pci_window_create(const pci_window_region_t *regions, size_t count,
		pci_window_t **out_window) {
	if(!regions || !out_window || count == 0 || count > PCI_WINDOW_MAX_REGIONS)
		return -EINVAL;
	*out_window = NULL;
	for(size_t i = 0; i < count; i++) {
		if(!region_valid(&regions[i])) return -EINVAL;
		for(size_t j = 0; j < i; j++)
			if(regions_overlap(&regions[i], &regions[j])) return -EINVAL;
	}
	pci_window_t *window = window_pool_take();
	if(!window) return -ENOSPC;
	kobject_init(&window->object, KOBJECT_TYPE_PCI_WINDOW,
		pci_window_release);
	window->region_count = count;
	for(size_t i = 0; i < count; i++) window->regions[i] = regions[i];
	*out_window = window;
	return 0;
}

void pci_window_put(pci_window_t *window) {
	if(window) kobject_put(&window->object);
}

int pci_window_create_from_mcfg(uint32_t index, pci_window_t **out_window) {
	if(!out_window) return -EINVAL;
	*out_window = NULL;
	const void *table = NULL;
	size_t table_length = 0;
	if(acpi_table_find("MCFG", &table, &table_length) != 0)
		return -ENODEV;
	const struct acpi_mcfg *mcfg = table;
	if(!mcfg || table_length < sizeof(*mcfg)
			|| mcfg->hdr.length < sizeof(*mcfg)
			|| mcfg->hdr.length > table_length
			|| (mcfg->hdr.length - sizeof(*mcfg))
				% sizeof(*mcfg->entries) != 0)
		return -ENODEV;
	size_t count = (mcfg->hdr.length - sizeof(*mcfg))
		/ sizeof(*mcfg->entries);
	if(index >= count) return -ENOENT;
	const struct acpi_mcfg_allocation *entry = &mcfg->entries[index];
	if(entry->end_bus < entry->start_bus) return -ENODEV;
	pci_window_region_t region = {
		.segment = entry->segment,
		.start_bus = entry->start_bus,
		.end_bus = entry->end_bus,
		.physical_start = entry->address,
		.length = (uint64_t)(entry->end_bus - entry->start_bus + 1)
			* PCI_WINDOW_BUS_BYTES,
	};
	int ret = pci_window_create(&region, 1, out_window);
	return ret;
}

int pci_window_describe(const pci_window_t *window, size_t index,
		pci_window_descriptor_t *out_descriptor) {
	if(!window || !out_descriptor || index >= window->region_count)
		return -ERANGE;
	const pci_window_region_t *region = &window->regions[index];
	*out_descriptor = (pci_window_descriptor_t) {
		.segment = region->segment,
		.start_bus = region->start_bus,
		.end_bus = region->end_bus,
		.flags = 0,
		.length = region->length,
	};
	return 0;
}

int pci_window_validate_map(const pci_window_t *window, size_t index,
		uint64_t offset, uint64_t length, uintptr_t vaddr) {
	if(!window || index >= window->region_count || !length
			|| (offset & (MEM_4K - 1)) || (length & (MEM_4K - 1))
			|| !vaddr || (vaddr & (MEM_4K - 1)))
		return -EINVAL;
	const pci_window_region_t *region = &window->regions[index];
	if(offset > region->length || length > region->length - offset)
		return -ERANGE;
	if(vaddr < ZERO_USER_VADDR_MIN || vaddr >= ZERO_USER_VADDR_MAX)
		return -EINVAL;
	if(length > ZERO_USER_VADDR_MAX - vaddr)
		return -ERANGE;
	return 0;
}


#define PCI_WINDOW_MAPPING_POOL_CAPACITY 8U

typedef struct pci_window_mapping {
	kobject_t object;
	address_space_mapping_t common;
	pci_window_t *window;
	address_space_t *address_space;
	uintptr_t vaddr;
	size_t length;
	bool mapped;
	bool uses_2m;
	bool operation_held;
	uint8_t pool_slot;
} pci_window_mapping_t;

static pci_window_mapping_t mapping_pool[PCI_WINDOW_MAPPING_POOL_CAPACITY];
static uint32_t mapping_pool_used[PCI_WINDOW_MAPPING_POOL_CAPACITY];

static pci_window_mapping_t *mapping_pool_take(void) {
	for(uint32_t i = 0; i < PCI_WINDOW_MAPPING_POOL_CAPACITY; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&mapping_pool_used[i], &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) continue;
		pci_window_mapping_t *mapping = &mapping_pool[i];
		memset(mapping, 0, sizeof(*mapping));
		mapping->pool_slot = (uint8_t)i;
		return mapping;
	}
	return NULL;
}

static void mapping_pool_release(uint8_t slot) {
	if(slot >= PCI_WINDOW_MAPPING_POOL_CAPACITY)
		panic("pci window: mapping slot out of range");
	uint32_t expected = 1;
	if(!atomic_compare_exchange_strong(&mapping_pool_used[slot], &expected, 0,
		ATOMIC_RELEASE, ATOMIC_RELAXED))
		panic("pci window: mapping pool release mismatch");
}

static bool mapping_retain(address_space_mapping_t *common) {
	return kobject_try_get(&container_of(common, pci_window_mapping_t,
		common)->object);
}

static void mapping_release_common(address_space_mapping_t *common) {
	kobject_put(&container_of(common, pci_window_mapping_t, common)->object);
}

static void mapping_release(kobject_t *base) {
	pci_window_mapping_t *mapping = container_of(base,
		pci_window_mapping_t, object);
	if(mapping->mapped) panic("pci window: releasing mapped object");
	mapping_pool_release(mapping->pool_slot);
}

static int mapping_unmap(pci_window_mapping_t *mapping) {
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
	size_t step = mapping->uses_2m ? MEM_2M : MEM_4K;
	for(size_t offset = 0; offset < mapping->length; offset += step) {
		int page_ret = mapping->uses_2m
			? paging_unmap_2m_unlocked(space->pgd, mapping->vaddr + offset,
				&reclaim)
			: paging_unmap_unlocked(space->pgd, mapping->vaddr + offset,
				&reclaim);
		if(page_ret != 0 && page_ret != -ENOENT && ret == 0) ret = page_ret;
	}
	if(ret == 0) {
		mapping->mapped = false;
		address_space_mapping_remove_locked(&mapping->common);
	}
	ranked_spinlock_release(&space->page_table_lock, flags);
	if(ret == 0) {
		for(size_t offset = 0; offset < mapping->length; offset += step)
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
	int ret = mapping_unmap(container_of(common, pci_window_mapping_t,
		common));
	return ret == -EKEYREVOKED ? ADDRESS_SPACE_MAPPING_UNMAP_STALE : ret;
}

static int mapping_unmap_window(pci_window_t *window) {
	for(uint32_t i = 0; i < PCI_WINDOW_MAPPING_POOL_CAPACITY; i++) {
		if(!atomic_load(&mapping_pool_used[i], ATOMIC_ACQUIRE)) continue;
		pci_window_mapping_t *mapping = &mapping_pool[i];
		if(mapping->window != window) continue;
		int ret = mapping_unmap(mapping);
		if(ret != 0 && ret != -EKEYREVOKED) return ret;
	}
	return 0;
}

int pci_window_bind_close(pci_window_t *window, capability_table_t *table,
		cap_handle_t handle) {
	if(!window || !table || handle == CAP_HANDLE_INVALID) return -EINVAL;
	capability_dependency_init(&window->close_dependency);
	int ret = capability_authority_ref_acquire(table, handle,
		&window->close_authority);
	if(ret == 0) ret = capability_dependency_attach(table, handle,
		&window->close_authority, pci_window_close_wake, window,
		&window->close_dependency);
	/*
	 * dependency 只在 cap node 存活期内使用 authority；cap node 自己持对象引用。
	 * 不能把 authority ref 留在 window 里，否则 window 会持有自身引用而永不 release。
	 */
	capability_authority_ref_release(&window->close_authority);
	return ret;
}

int pci_window_bind_authority(pci_window_t *window, capability_table_t *table,
		cap_handle_t authority_handle, cap_handle_t window_handle) {
	if(!window || !table || authority_handle == CAP_HANDLE_INVALID
			|| window_handle == CAP_HANDLE_INVALID)
		return -EINVAL;
	window->owner_table = table;
	window->window_handle = window_handle;
	capability_dependency_init(&window->authority_dependency);
	capability_authority_ref_t authority = {0};
	int ret = capability_authority_ref_acquire(table, authority_handle,
		&authority);
	if(ret == 0) ret = capability_dependency_attach(table, authority_handle,
		&authority, pci_window_authority_wake, window,
		&window->authority_dependency);
	capability_authority_ref_release(&authority);
	return ret;
}

int pci_window_map(pci_window_t *window, address_space_t *address_space,
		uint64_t offset, uint64_t length, uintptr_t vaddr) {
	int ret = pci_window_validate_map(window, 0, offset, length, vaddr);
	if(ret != 0) return ret;
	if(!address_space || !address_space_try_reserve_operation(address_space))
		return -EOBJCLOSED;
	pci_window_mapping_t *mapping = mapping_pool_take();
	if(!mapping) {
		address_space_release_active(address_space);
		return -ENOSPC;
	}
	kobject_init(&mapping->object, KOBJECT_TYPE_INTERNAL_PCI_WINDOW_MAPPING,
		mapping_release);
	mapping->window = window;
	mapping->address_space = address_space;
	mapping->vaddr = vaddr;
	mapping->length = length;
	mapping->operation_held = true;
	address_space_mapping_init(&mapping->common, address_space, mapping_retain,
		mapping_release_common, mapping_unmap_common);
	uintptr_t physical = (uintptr_t)window->regions[0].physical_start
		+ (uintptr_t)offset;
	bool use_2m = !((offset | length | vaddr | physical) & (MEM_2M - 1))
		&& length >= MEM_2M;
	mapping->uses_2m = use_2m;
	size_t step = use_2m ? MEM_2M : MEM_4K;
	size_t mapped = 0;
	for(; mapped < length; mapped += step) {
		irq_flags_t flags = ranked_spinlock_acquire(
			&address_space->page_table_lock);
		ret = use_2m
			? paging_map_2m_noreplace_unlocked(address_space->pgd,
				vaddr + mapped, physical + mapped,
				PAGE_US | PAGE_NX | PAGE_CD | PAGE_WT)
			: paging_map_user_physical_uc_nx_unlocked(address_space->pgd,
				vaddr + mapped, physical + mapped, false);
		ranked_spinlock_release(&address_space->page_table_lock, flags);
		if(ret != 0) break;
	}
	if(ret != 0) {
		paging_reclaim_batch_t reclaim;
		paging_reclaim_batch_init(&reclaim);
		while(mapped != 0) {
			mapped -= step;
			irq_flags_t flags = ranked_spinlock_acquire(
				&address_space->page_table_lock);
			int rollback = use_2m
				? paging_unmap_2m_unlocked(address_space->pgd,
					vaddr + mapped, &reclaim)
				: paging_unmap_unlocked(address_space->pgd,
					vaddr + mapped, &reclaim);
			ranked_spinlock_release(&address_space->page_table_lock, flags);
			if(rollback != 0 && rollback != -ENOENT)
				panic("pci window: rollback failed");
		}
		paging_reclaim_batch_release(&reclaim);
		if(mapping->operation_held) {
			mapping->operation_held = false;
			address_space_release_active(address_space);
		}
		kobject_put(&mapping->object);
		return ret;
	}
	irq_flags_t flags = ranked_spinlock_acquire(&address_space->page_table_lock);
	mapping->mapped = true;
	address_space_mapping_publish_locked(&mapping->common);
	ranked_spinlock_release(&address_space->page_table_lock, flags);
	for(size_t page = 0; page < length; page += step)
		paging_flush_tlb(address_space->pgd, vaddr + page);
	kobject_put(&mapping->object);
	return 0;
}

int pci_window_unmap(pci_window_t *window, address_space_t *address_space,
		uintptr_t vaddr, uint64_t length) {
	if(!window || !address_space || !length || (vaddr & (MEM_4K - 1))
			|| (length & (MEM_4K - 1)))
		return -EINVAL;
	for(uint32_t i = 0; i < PCI_WINDOW_MAPPING_POOL_CAPACITY; i++) {
		if(!atomic_load(&mapping_pool_used[i], ATOMIC_ACQUIRE)) continue;
		pci_window_mapping_t *mapping = &mapping_pool[i];
		if(mapping->window != window || mapping->address_space != address_space
				|| mapping->vaddr != vaddr || mapping->length != length)
			continue;
		return mapping_unmap(mapping);
	}
	return -ENOENT;
}

#ifdef ZERO_HOST_TEST
int pci_window_create_for_test(const pci_window_region_t *regions,
		size_t count, pci_window_t **out_window) {
	return pci_window_create(regions, count, out_window);
}
#endif
