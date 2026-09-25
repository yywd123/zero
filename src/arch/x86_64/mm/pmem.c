#include <mm/pmem.h>
#include <mm/buddy.h>
#include <mm/vmem.h>
#include <kernel/paging.h>

#include <kernel/panic.h>
#include <utils/math_helper.h>
#include <utils/memutils.h>

#define X86_LOW_MEMORY_LIMIT 0x100000
#define PMEM_WITHHELD_CAPACITY 4096

typedef enum pmem_withheld_state {
	PMEM_WITHHELD_EMPTY,
	PMEM_WITHHELD_ITERABLE,
	PMEM_WITHHELD_INTERNAL_ONLY,
	PMEM_WITHHELD_RELEASED,
} pmem_withheld_state_t;

static pmem_withheld_range_t g_withheld_ranges[PMEM_WITHHELD_CAPACITY];
static size_t g_withheld_count;
static pmem_withheld_state_t g_withheld_state;

static bool usable_range(const boot_memory_entry_t *entry, uintptr_t *start,
	uint64_t *pages) {
	if(!(entry->attributes & BOOT_MEMORY_MANAGEABLE)
			|| entry->owner != BOOT_MEMORY_OWNER_NONE
			|| entry->page_count == 0)
		return false;

	*start = entry->physical_start;
	*pages = entry->page_count;
	if(*start < X86_LOW_MEMORY_LIMIT) {
		uint64_t skip_pages = (X86_LOW_MEMORY_LIMIT - *start) >> MEM_4KSHIFT;
		if(skip_pages >= *pages) return false;
		*start = X86_LOW_MEMORY_LIMIT;
		*pages -= skip_pages;
	}
	return true;
}

static bool bootstrap_usable_range(const boot_memory_entry_t *entry,
		uintptr_t *start, uint64_t *pages) {
	return (entry->attributes & BOOT_MEMORY_BOOTSTRAP_MAPPED)
		&& usable_range(entry, start, pages);
}

typedef struct metadata_search_context {
	uint64_t metadata_pages;
	uintptr_t metadata_start;
} metadata_search_context_t;

static int find_metadata_range(void *callback_private,
		const boot_memory_entry_t *entry) {
	metadata_search_context_t *context = callback_private;
	if(context->metadata_start) return 0;
	uintptr_t start;
	uint64_t pages;
	if(bootstrap_usable_range(entry, &start, &pages)
			&& pages >= context->metadata_pages)
		context->metadata_start = start;
	return 0;
}

typedef struct memory_publish_context {
	uintptr_t metadata_start;
	uintptr_t metadata_end;
} memory_publish_context_t;

static int remember_withheld_range(const boot_memory_entry_t *entry,
		uintptr_t start, uint64_t pages) {
	if(entry->attributes & BOOT_MEMORY_BOOTSTRAP_MAPPED) return 0;
	if(g_withheld_count != 0) {
		pmem_withheld_range_t *previous =
			&g_withheld_ranges[g_withheld_count - 1];
		if(previous->page_count <= (UINTPTR_MAX >> MEM_4KSHIFT)) {
			uintptr_t previous_bytes =
				(uintptr_t)previous->page_count << MEM_4KSHIFT;
			if(previous->physical_start <= UINTPTR_MAX - previous_bytes
					&& previous->physical_start + previous_bytes == start) {
				previous->page_count += pages;
				return 0;
			}
		}
	}
	if(g_withheld_count >= PMEM_WITHHELD_CAPACITY) return -ENOSPC;
	g_withheld_ranges[g_withheld_count++] = (pmem_withheld_range_t) {
		.physical_start = start,
		.page_count = pages,
	};
	return 0;
}

static int publish_usable_range(void *callback_private,
		const boot_memory_entry_t *entry) {
	memory_publish_context_t *context = callback_private;
	uintptr_t start;
	uint64_t pages;
	if(!usable_range(entry, &start, &pages)) return 0;
	if(!(entry->attributes & BOOT_MEMORY_BOOTSTRAP_MAPPED))
		return remember_withheld_range(entry, start, pages);
	if(pages > (UINTPTR_MAX >> MEM_4KSHIFT)) return -EOVERFLOW;
	uintptr_t length = (uintptr_t)pages << MEM_4KSHIFT;
	if(start > UINTPTR_MAX - length) return -EOVERFLOW;
	uintptr_t end = start + length;
	if(end <= context->metadata_start || start >= context->metadata_end) {
		buddy_add_region(start, pages);
		return 0;
	}
	if(start < context->metadata_start)
		buddy_add_region(start,
			(context->metadata_start - start) >> MEM_4KSHIFT);
	if(end > context->metadata_end)
		buddy_add_region(context->metadata_end,
			(end - context->metadata_end) >> MEM_4KSHIFT);
	return 0;
}

int pmem_do_arch_init(const boot_memory_query_ops_t *queries,
		boot_query_scope_t *scope) {
	if(g_withheld_state != PMEM_WITHHELD_EMPTY) return -EALREADY;
	uint64_t metadata_pages =
		math_roundup(g_pages_nr_entries * sizeof(page_t), MEM_4K) >> MEM_4KSHIFT;
	if(metadata_pages == 0) return -ENOMEM;
	metadata_search_context_t search = { .metadata_pages = metadata_pages };
	int ret = queries->for_each(scope, find_metadata_range, &search);
	if(ret != 0) return ret;
	if(!search.metadata_start) return -ENOMEM;
	pmem_init_mmap(vmem_higher_half(search.metadata_start));
	if(metadata_pages > (UINTPTR_MAX >> MEM_4KSHIFT)) return -EOVERFLOW;
	uintptr_t metadata_length = metadata_pages << MEM_4KSHIFT;
	if(search.metadata_start > UINTPTR_MAX - metadata_length)
		return -EOVERFLOW;
	memory_publish_context_t publish = {
		.metadata_start = search.metadata_start,
		.metadata_end = search.metadata_start + metadata_length,
	};
	ret = queries->for_each(scope, publish_usable_range, &publish);
	if(ret != 0) return ret;
	g_withheld_state = PMEM_WITHHELD_ITERABLE;
	return 0;
}

int pmem_for_each_withheld_range(pmem_withheld_range_callback_t callback,
		void *callback_private) {
	if(!callback || g_withheld_state != PMEM_WITHHELD_ITERABLE)
		return -EPERM;
	for(size_t i = 0; i < g_withheld_count; ++i) {
		int ret = callback(callback_private, &g_withheld_ranges[i]);
		if(ret != 0) return ret;
	}
	return 0;
}

int pmem_close_withheld_iteration(void) {
	if(g_withheld_state != PMEM_WITHHELD_ITERABLE) return -EINVAL;
	g_withheld_state = PMEM_WITHHELD_INTERNAL_ONLY;
	return 0;
}

int pmem_publish_withheld_memory(void) {
	if(g_withheld_state != PMEM_WITHHELD_INTERNAL_ONLY) return -EINVAL;
	for(size_t i = 0; i < g_withheld_count; ++i) {
		const pmem_withheld_range_t *range = &g_withheld_ranges[i];
		if(!paging_physical_range_in_direct_map_window(range->physical_start,
				range->page_count << MEM_4KSHIFT))
			return -ERANGE;
		buddy_add_region(range->physical_start, range->page_count);
	}
	buddy_zone_init();
	g_withheld_state = PMEM_WITHHELD_RELEASED;
	return 0;
}

size_t pmem_withheld_range_count(void) {
	return g_withheld_count;
}

#ifdef ZERO_HOST_TEST
void pmem_test_reset_withheld(void) {
	memset(g_withheld_ranges, 0, sizeof(g_withheld_ranges));
	g_withheld_count = 0;
	g_withheld_state = PMEM_WITHHELD_ITERABLE;
}

int pmem_test_add_withheld(uintptr_t physical_start, uint64_t page_count) {
	if((physical_start & MEM_4KMASK) != 0 || page_count == 0
			|| g_withheld_state != PMEM_WITHHELD_ITERABLE)
		return -EINVAL;
	if(g_withheld_count != 0) {
		pmem_withheld_range_t *previous =
			&g_withheld_ranges[g_withheld_count - 1];
		if(previous->page_count <= (UINTPTR_MAX >> MEM_4KSHIFT)) {
			uintptr_t previous_bytes =
				(uintptr_t)previous->page_count << MEM_4KSHIFT;
			if(previous->physical_start <= UINTPTR_MAX - previous_bytes
					&& previous->physical_start + previous_bytes == physical_start) {
				previous->page_count += page_count;
				return 0;
			}
		}
	}
	if(g_withheld_count >= PMEM_WITHHELD_CAPACITY) return -ENOSPC;
	g_withheld_ranges[g_withheld_count++] = (pmem_withheld_range_t) {
		.physical_start = physical_start,
		.page_count = page_count,
	};
	return 0;
}
#endif
