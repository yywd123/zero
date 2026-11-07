#include <mm/firmware_memory.h>
#include <utils/memutils.h>

static firmware_memory_region_t g_regions[FIRMWARE_MEMORY_REGION_CAPACITY];
static size_t g_region_count;
static bool g_complete = true;

static bool is_acpi_region(const boot_memory_entry_t *entry) {
	return entry->firmware_class == BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM
		|| entry->firmware_class == BOOT_MEMORY_FIRMWARE_ACPI_NVS;
}

void firmware_memory_reset(void) {
	memset(g_regions, 0, sizeof(g_regions));
	g_region_count = 0;
	g_complete = true;
}

int firmware_memory_capture(const boot_memory_entry_t *entry) {
	if(!entry || !g_complete) return -EINVAL;
	if(!is_acpi_region(entry)) return 0;
	if(entry->page_count == 0
			|| (entry->physical_start & MEM_4KMASK)
			|| entry->page_count > (UINTPTR_MAX >> MEM_4KSHIFT)) {
		g_complete = false;
		return -EINVAL;
	}
	uintptr_t bytes = (uintptr_t)entry->page_count << MEM_4KSHIFT;
	if(entry->physical_start > UINTPTR_MAX - bytes) {
		g_complete = false;
		return -EOVERFLOW;
	}
	uintptr_t end = entry->physical_start + bytes;

	for(size_t i = 0; i < g_region_count; i++) {
		uintptr_t other_start = g_regions[i].physical_start;
		if(g_regions[i].page_count > (UINTPTR_MAX >> MEM_4KSHIFT)) {
			g_complete = false;
			return -EOVERFLOW;
		}
		uintptr_t other_bytes =
			(uintptr_t)g_regions[i].page_count << MEM_4KSHIFT;
		uintptr_t other_end = other_start + other_bytes;
		if(entry->physical_start < other_end && other_start < end) {
			g_complete = false;
			return -EINVAL;
		}
	}

	for(size_t i = 0; i < g_region_count; i++) {
		firmware_memory_region_t *region = &g_regions[i];
		if(region->firmware_class != entry->firmware_class) continue;
		uintptr_t region_bytes =
			(uintptr_t)region->page_count << MEM_4KSHIFT;
		uintptr_t region_end = region->physical_start + region_bytes;
		if(region_end == entry->physical_start) {
			if(region->page_count > UINT64_MAX - entry->page_count) {
				g_complete = false;
				return -EOVERFLOW;
			}
			region->page_count += entry->page_count;
			return 0;
		}
		if(end == region->physical_start) {
			if(entry->page_count > UINT64_MAX - region->page_count) {
				g_complete = false;
				return -EOVERFLOW;
			}
			region->page_count += entry->page_count;
			region->physical_start = entry->physical_start;
			return 0;
		}
	}

	if(g_region_count >= FIRMWARE_MEMORY_REGION_CAPACITY) {
		g_complete = false;
		return -ENOSPC;
	}
	g_regions[g_region_count++] = (firmware_memory_region_t) {
		.physical_start = entry->physical_start,
		.page_count = entry->page_count,
		.firmware_class = entry->firmware_class,
	};
	return 0;
}

int firmware_memory_include_rsdp(uintptr_t physical) {
	if(!g_complete || physical == 0 || (physical & MEM_4KMASK))
		return -EINVAL;
	uintptr_t end = physical + MEM_4K;
	if(end < physical) {
		g_complete = false;
		return -EOVERFLOW;
	}
	for(size_t i = 0; i < g_region_count; i++) {
		uintptr_t start = g_regions[i].physical_start;
		if(g_regions[i].page_count > (UINTPTR_MAX >> MEM_4KSHIFT)) {
			g_complete = false;
			return -EOVERFLOW;
		}
		uintptr_t bytes = (uintptr_t)g_regions[i].page_count << MEM_4KSHIFT;
		uintptr_t region_end = start + bytes;
		if(physical >= start && end <= region_end)
			return 0;
		if(!(end <= start || physical >= region_end)) {
			g_complete = false;
			return -EINVAL;
		}
	}
	if(g_region_count >= FIRMWARE_MEMORY_REGION_CAPACITY) {
		g_complete = false;
		return -ENOSPC;
	}
	g_regions[g_region_count++] = (firmware_memory_region_t) {
		.physical_start = physical,
		.page_count = 1,
		.firmware_class = BOOT_MEMORY_FIRMWARE_ACPI_RECLAIM,
	};
	return 0;
}

size_t firmware_memory_region_count(void) {
	return g_region_count;
}

const firmware_memory_region_t *firmware_memory_region_at(size_t index) {
	return index < g_region_count ? &g_regions[index] : NULL;
}

bool firmware_memory_ledger_complete(void) {
	return g_complete;
}
