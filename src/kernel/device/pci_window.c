#include <kernel/pci_window.h>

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

static void pci_window_release(kobject_t *base) {
	pci_window_t *window = container_of(base, pci_window_t, object);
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

#ifdef ZERO_HOST_TEST
int pci_window_create_for_test(const pci_window_region_t *regions,
		size_t count, pci_window_t **out_window) {
	return pci_window_create(regions, count, out_window);
}
#endif
