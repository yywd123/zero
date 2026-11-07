#include <kernel/firmware_window.h>

#include <kernel/address_space.h>
#include <kernel/panic.h>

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
	kobject_init(&window->object, KOBJECT_TYPE_INTERNAL_FIRMWARE_WINDOW,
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
