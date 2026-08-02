#include "integration_test_framework.h"

#include <kernel/console.h>
#include <kernel/log.h>
#include <mm/buddy.h>
#include <mm/kmalloc.h>
#include <mm/slub.h>
#include <mm/vmem.h>
#include <utils/memutils.h>

static char console_probe_buffer[128];
static size_t console_probe_length;

static void console_probe_write(const char *data, size_t length) {
	for(size_t i = 0; i < length
			&& console_probe_length < sizeof(console_probe_buffer); ++i)
		console_probe_buffer[console_probe_length++] = data[i];
}

static console_t console_probe = {
	.name = "integration-probe",
	.write = console_probe_write,
};

static int64_t test_console_lifecycle(void) {
	console_probe_length = 0;
	if(console_register(&console_probe) != 0) return -EINVAL;
	if(console_register(&console_probe) != -EEXIST) return -EINVAL;
	printk("console-lifecycle-probe\n");
	if(console_probe_length == 0) return -EIO;
	if(console_unregister(&console_probe) != 0) return -EINVAL;
	size_t retired_length = console_probe_length;
	printk("console-lifecycle-retired\n");
	if(console_probe_length != retired_length) return -EIO;
	if(console_unregister(&console_probe) != -ENOENT) return -EINVAL;
	return 0;
}

static int64_t test_allocator_contract_and_reclaim(void) {
	static const size_t sizes[] = {
		1, 16, 17, 63, 96, 191, 511, 1024, 1025, 2048
	};
	static const uint8_t flags[] = { 0, SLUB_DMA32, SLUB_DMA };
	enum { COPIES = 4, OBJECT_COUNT = 3 * 10 * COPIES };
	void *objects[OBJECT_COUNT];
	slub_cache_t *caches[OBJECT_COUNT];
	uint8_t requested_zones[OBJECT_COUNT];
	size_t count = 0;
	uint64_t baseline = buddy_allocated_pages();

	if(buddy_get_suitable_order((1ULL << BUDDY_MAX_ORDER) + 1) != -E2BIG
			|| kmalloc_get_cache(16, SLUB_DMA | SLUB_DMA32) != NULL
			|| kmalloc_get_cache(16, BIT(7)) != NULL
			|| kmalloc(16, SLUB_DMA | SLUB_DMA32) != NULL
			|| kmalloc(16, BIT(7)) != NULL
			|| kmalloc(KMALLOC_MAX_OBJECT_SIZE + 1, 0) != NULL)
		return -EINVAL;

	for(size_t f = 0; f < sizeof(flags) / sizeof(flags[0]); f++) {
		uint8_t requested_zone = flags[f] == SLUB_DMA ? ZONE_DMA
			: flags[f] == SLUB_DMA32 ? ZONE_DMA32 : ZONE_NORMAL;
		for(size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
			slub_cache_t *cache = kmalloc_get_cache(sizes[s], flags[f]);
			if(!cache) return -ENOMEM;
			for(size_t copy = 0; copy < COPIES; copy++) {
				void *object = kmalloc(sizes[s], flags[f]);
				if(!object || (uintptr_t)object % cache->align != 0)
					return -ENOMEM;
				uint64_t pfn = vmem_higher_half_pfn((uintptr_t)object);
				uint8_t actual_zone = buddy_calc_pfn_zone_id(pfn, 0);
				if(!ZONE_IS_INDEX_VALID(actual_zone)
						|| actual_zone > requested_zone)
					return -ERANGE;
				memset(object, (int)(count ^ 0xa5), sizes[s]);
				objects[count] = object;
				caches[count] = cache;
				requested_zones[count] = requested_zone;
				count++;
			}
		}
	}

	while(count != 0) {
		count--;
		uintptr_t pfn = vmem_higher_half_pfn((uintptr_t)objects[count]);
		if(caches[count]->zone != requested_zones[count]
				|| buddy_calc_pfn_zone_id(pfn, 0) > requested_zones[count])
			return -ERANGE;
		kfree(objects[count]);
	}

	for(uint8_t order = 0; order <= 3; order++) {
		page_t *page = buddy_alloc(ZONE_NORMAL, order);
		if(!page || !(page->flags & PG_BUDDY_ALLOCATED)
				|| (page->flags & PG_BUDDY))
			return -ENOMEM;
		buddy_free(page);
		if(page->flags & PG_BUDDY_ALLOCATED) return -EFAULT;
	}

	slub_cache_t *oom_cache = kmalloc_get_cache(2048, SLUB_DMA);
	if(!oom_cache) return -ENOMEM;
	irq_flags_t cache_irq_flags = irq_spinlock_acquire(&oom_cache->lock);
	bool cache_empty = list_empty(&oom_cache->partial_slabs)
		&& list_empty(&oom_cache->full_slabs);
	irq_spinlock_release(&oom_cache->lock, cache_irq_flags);
	if(!cache_empty) return -EBUSY;

	uint64_t oom_baseline = buddy_allocated_pages();
	slub_test_fail_next_extend(oom_cache);
	if(slub_allocate(oom_cache) != NULL
			|| buddy_allocated_pages() != oom_baseline)
		return -ENOMEM;
	void *recovery = slub_allocate(oom_cache);
	if(!recovery) return -ENOMEM;
	slub_free(recovery);
	if(buddy_allocated_pages() != oom_baseline) return -ENOMEM;
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t tests[] = {
	{ "allocator_reclaim", test_allocator_contract_and_reclaim, 1 },
	{ "console_lifecycle", test_console_lifecycle, 1 },
};

const integration_test_suite_t integration_test_console_allocator_suite = {
	.name = "console_allocator",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
