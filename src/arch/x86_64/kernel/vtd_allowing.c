#include <kernel/vtd_allowing.h>

#include <utils/memutils.h>
#include <zero/errno.h>

#define VTD_SL_READ UINT64_C(1)
#define VTD_SL_WRITE UINT64_C(2)
#define VTD_SL_RW_MASK (VTD_SL_READ | VTD_SL_WRITE)
#define VTD_SL_PAGE_SIZE_BIT UINT64_C(0x80)
#define VTD_SL_ENTRY_MASK UINT64_C(0xfff)

static uint64_t sl_guest_limit(uint8_t width_bits) {
	return UINT64_C(1) << width_bits;
}

static uint64_t sl_physical_address_mask(uint8_t width_bits) {
	uint64_t mask = (UINT64_C(1) << width_bits) - UINT64_C(1);
	return mask & ~(VTD_SL_PAGE_SIZE - UINT64_C(1));
}

static bool sl_valid_shape(const vtd_unit_profile_t *unit) {
	return (unit->second_level_levels == 3
			&& unit->selected_agaw_bits == 39
			&& unit->context_aw == 1)
		|| (unit->second_level_levels == 4
			&& unit->selected_agaw_bits == 48
			&& unit->context_aw == 2);
}

static unsigned sl_index(uint64_t iova, uint8_t level) {
	return (unsigned)((iova >> (12U + (level - 1U) * 9U))
		& UINT64_C(0x1ff));
}

static bool sl_physical_fits(const vtd_sl_table_t *table,
		uintptr_t physical) {
	if(!physical || (physical & (VTD_SL_PAGE_SIZE - UINT64_C(1))))
		return false;
	uint64_t mask = sl_physical_address_mask(
		table->physical_address_width_bits);
	return ((uint64_t)physical & ~mask) == 0;
}

static vtd_sl_table_page_t *sl_find_page(vtd_sl_table_t *table,
		uintptr_t physical) {
	for(uint16_t i = 0; i < table->page_count; ++i)
		if(table->pages[i].physical == physical)
			return &table->pages[i];
	return NULL;
}

static const vtd_sl_table_page_t *sl_find_page_const(
		const vtd_sl_table_t *table, uintptr_t physical) {
	for(uint16_t i = 0; i < table->page_count; ++i)
		if(table->pages[i].physical == physical)
			return &table->pages[i];
	return NULL;
}

static int sl_page_append(vtd_sl_table_t *table, uint8_t level,
		uintptr_t *out_physical, void **out_virtual) {
	if(table->page_count >= VTD_SL_TABLE_MAX_PAGES)
		return -ENOSPC;
	uintptr_t physical = 0;
	void *virtual_address = NULL;
	int ret = table->allocator.allocate(table->allocator.private,
		&physical, &virtual_address);
	if(ret != 0) return ret;
	if(!virtual_address || !sl_physical_fits(table, physical)) {
		table->allocator.free(table->allocator.private,
			physical, virtual_address);
		return -EINVAL;
	}
	if(table->require_dma32_table_pages && physical > UINT32_MAX) {
		table->allocator.free(table->allocator.private,
			physical, virtual_address);
		return -ERANGE;
	}
	if(sl_find_page(table, physical)) {
		/* allocator 违反唯一页契约；不释放，避免破坏已有页表。 */
		return -EEXIST;
	}
	memset(virtual_address, 0, VTD_SL_PAGE_SIZE);
	table->pages[table->page_count] = (vtd_sl_table_page_t) {
		.physical = physical,
		.virtual_address = virtual_address,
		.level = level,
	};
	table->page_count++;
	if(out_physical) *out_physical = physical;
	if(out_virtual) *out_virtual = virtual_address;
	return 0;
}

int vtd_sl_table_init(vtd_sl_table_t *table,
		const vtd_activation_plan_t *plan, size_t unit,
		const vtd_table_page_allocator_t *allocator) {
	if(!table) return -EINVAL;
	memset(table, 0, sizeof(*table));
	if(!plan || !allocator || !allocator->allocate
			|| !allocator->free || plan->unit_count == 0
			|| plan->unit_count > DMAR_MAX_DRHDS
			|| unit >= plan->unit_count)
		return -EINVAL;
	const vtd_unit_profile_t *profile = &plan->units[unit];
	const vtd_unit_table_plan_t *table_plan = &plan->tables[unit];
	if(!sl_valid_shape(profile)
			|| profile->physical_address_width_bits == 0
			|| profile->physical_address_width_bits > 52
			|| table_plan->blocked_domain_id != profile->blocked_domain_id
			|| table_plan->selected_agaw_bits
				!= profile->selected_agaw_bits
			|| table_plan->second_level_levels
				!= profile->second_level_levels)
		return -EINVAL;
	table->allocator = *allocator;
	table->levels = profile->second_level_levels;
	table->address_width_bits = profile->selected_agaw_bits;
	table->physical_address_width_bits =
		profile->physical_address_width_bits;
	table->require_dma32_table_pages =
		table_plan->require_dma32_table_pages;
	int ret = sl_page_append(table, table->levels, NULL, NULL);
	if(ret != 0) {
		memset(table, 0, sizeof(*table));
		return ret;
	}
	return 0;
}

void vtd_sl_table_destroy(vtd_sl_table_t *table) {
	if(!table || table->page_count == 0)
		return;
	vtd_table_page_allocator_t allocator = table->allocator;
	for(uint16_t i = table->page_count; i > 0; --i) {
		const vtd_sl_table_page_t *page = &table->pages[i - 1U];
		allocator.free(allocator.private, page->physical,
			page->virtual_address);
	}
	memset(table, 0, sizeof(*table));
}

uintptr_t vtd_sl_table_root_physical(const vtd_sl_table_t *table) {
	if(!table || table->page_count == 0) return 0;
	return table->pages[0].physical;
}

static uint64_t sl_leaf_permissions(dma_iova_direction_t direction) {
	switch(direction) {
	case DMA_IOVA_DIR_TO_DEVICE:
		return VTD_SL_READ;
	case DMA_IOVA_DIR_FROM_DEVICE:
		return VTD_SL_WRITE;
	case DMA_IOVA_DIR_BIDIRECTIONAL:
		return VTD_SL_READ | VTD_SL_WRITE;
	default:
		return 0;
	}
}

static int sl_validate_iova(const vtd_sl_table_t *table, uint64_t iova) {
	if(!table || table->page_count == 0 || !sl_valid_shape(
			&(vtd_unit_profile_t) {
				.second_level_levels = table->levels,
				.selected_agaw_bits = table->address_width_bits,
				.context_aw = table->levels == 3 ? 1 : 2,
			}))
		return -EINVAL;
	if(iova & (VTD_SL_PAGE_SIZE - UINT64_C(1))) return -EINVAL;
	if(iova >= sl_guest_limit(table->address_width_bits)) return -ERANGE;
	return 0;
}

static int sl_entry_address(const vtd_sl_table_t *table, uint64_t entry,
		uintptr_t *out_address) {
	uint64_t mask = sl_physical_address_mask(
		table->physical_address_width_bits);
	if((entry & ~(mask | VTD_SL_RW_MASK)) != 0) return -EIO;
	if((entry & VTD_SL_RW_MASK) != VTD_SL_RW_MASK) return -EIO;
	if(entry & VTD_SL_PAGE_SIZE_BIT) return -EIO;
	uint64_t address = entry & mask;
	if(!address) return -EIO;
	*out_address = (uintptr_t)address;
	return 0;
}

static int sl_leaf_permissions_valid(const vtd_sl_table_t *table,
		uint64_t entry, uintptr_t *out_address) {
	if(entry & VTD_SL_PAGE_SIZE_BIT) return -EIO;
	uint64_t mask = sl_physical_address_mask(
		table->physical_address_width_bits);
	if((entry & ~(mask | VTD_SL_RW_MASK)) != 0) return -EIO;
	uint64_t permissions = entry & VTD_SL_RW_MASK;
	if(permissions == 0 || (entry & mask) == 0) return -EIO;
	uintptr_t address = (uintptr_t)(entry & mask);
	if(sl_find_page_const(table, address)) return -EIO;
	if(out_address) *out_address = address;
	return 0;
}

static int sl_walk_leaf(const vtd_sl_table_t *table, uint64_t iova,
		uint64_t **out_slot) {
	uint64_t *page = table->pages[0].virtual_address;
	for(uint8_t level = table->levels; level > 1U; --level) {
		unsigned index = sl_index(iova, level);
		uint64_t entry = page[index];
		if(entry == 0) return -ENOENT;
		uintptr_t next_physical = 0;
		int ret = sl_entry_address(table, entry, &next_physical);
		if(ret != 0) return ret;
		const vtd_sl_table_page_t *next =
			sl_find_page_const(table, next_physical);
		if(!next || next->level != level - 1U) return -EIO;
		page = next->virtual_address;
	}
	unsigned index = sl_index(iova, 1U);
	uint64_t *slot = &page[index];
	if(out_slot) *out_slot = slot;
	return *slot == 0 ? -ENOENT : 0;
}

int vtd_sl_table_map(vtd_sl_table_t *table, uint64_t iova,
		uintptr_t physical, dma_iova_direction_t direction) {
	int ret = sl_validate_iova(table, iova);
	if(ret != 0) return ret;
	if(!sl_physical_fits(table, physical)) return -EINVAL;
	if(sl_find_page(table, physical)) return -EINVAL;
	uint64_t permissions = sl_leaf_permissions(direction);
	if(permissions == 0) return -EINVAL;

	uint64_t *page = table->pages[0].virtual_address;
	uint16_t original_pages = table->page_count;
	uint64_t *new_slots[4];
	size_t new_count = 0;
	for(uint8_t level = table->levels; level > 1U; --level) {
		unsigned index = sl_index(iova, level);
		uint64_t entry = page[index];
		if(entry == 0) {
			if(table->page_count >= VTD_SL_TABLE_MAX_PAGES) {
				ret = -ENOSPC;
				goto fail;
			}
			uintptr_t next_physical = 0;
			void *next_virtual = NULL;
			ret = sl_page_append(table, level - 1U,
				&next_physical, &next_virtual);
			if(ret != 0) goto fail;
			page[index] = (uint64_t)next_physical
				| VTD_SL_RW_MASK;
			new_slots[new_count++] = &page[index];
			page = next_virtual;
			continue;
		}
		uintptr_t next_physical = 0;
		ret = sl_entry_address(table, entry, &next_physical);
		if(ret != 0) goto fail;
		vtd_sl_table_page_t *next =
			sl_find_page(table, next_physical);
		if(!next || next->level != level - 1U) {
			ret = -EIO;
			goto fail;
		}
		page = next->virtual_address;
	}
	unsigned leaf_index = sl_index(iova, 1U);
	if(page[leaf_index] != 0) {
		ret = sl_leaf_permissions_valid(table, page[leaf_index], NULL);
		if(ret != 0) goto fail;
		ret = -EEXIST;
		goto fail;
	}
	page[leaf_index] = (uint64_t)physical | permissions;
	table->mapping_count++;
	return 0;

fail:
	for(size_t i = new_count; i > 0; --i)
		*new_slots[i - 1U] = 0;
	for(uint16_t i = table->page_count; i > original_pages; --i) {
		const vtd_sl_table_page_t *allocated = &table->pages[i - 1U];
		table->allocator.free(table->allocator.private,
			allocated->physical, allocated->virtual_address);
	}
	table->page_count = original_pages;
	return ret;
}

int vtd_sl_table_unmap(vtd_sl_table_t *table, uint64_t iova) {
	int ret = sl_validate_iova(table, iova);
	if(ret != 0) return ret;
	uint64_t *slot = NULL;
	ret = sl_walk_leaf(table, iova, &slot);
	if(ret != 0) return ret;
	uintptr_t unused = 0;
	ret = sl_leaf_permissions_valid(table, *slot, &unused);
	if(ret != 0) return ret;
	if(table->mapping_count == 0) return -EIO;
	*slot = 0;
	table->mapping_count--;
	return 0;
}

int vtd_sl_table_translate(const vtd_sl_table_t *table, uint64_t iova,
		uintptr_t *out_physical, dma_iova_direction_t *out_direction) {
	int ret = sl_validate_iova(table, iova);
	if(ret != 0) return ret;
	uint64_t *slot = NULL;
	ret = sl_walk_leaf(table, iova, &slot);
	if(ret != 0) return ret;
	uintptr_t address = 0;
	ret = sl_leaf_permissions_valid(table, *slot, &address);
	if(ret != 0) return ret;
	if(out_physical) *out_physical = address;
	if(out_direction) {
		uint64_t permissions = *slot & VTD_SL_RW_MASK;
		if(permissions == VTD_SL_READ)
			*out_direction = DMA_IOVA_DIR_TO_DEVICE;
		else if(permissions == VTD_SL_WRITE)
			*out_direction = DMA_IOVA_DIR_FROM_DEVICE;
		else
			*out_direction = DMA_IOVA_DIR_BIDIRECTIONAL;
	}
	return 0;
}

int vtd_allowing_context_build(const vtd_unit_profile_t *unit,
		uint16_t domain_id, uintptr_t root_physical,
		uint64_t *out_low, uint64_t *out_high) {
	if(!unit || !out_low || !out_high || !sl_valid_shape(unit)
			|| unit->physical_address_width_bits == 0
			|| unit->physical_address_width_bits > 52)
		return -EINVAL;
	if(domain_id == 0 || domain_id == unit->blocked_domain_id
			|| (uint32_t)domain_id >= unit->domain_count)
		return -EINVAL;
	if(!root_physical
			|| (root_physical & (VTD_SL_PAGE_SIZE - UINT64_C(1))))
		return -EINVAL;
	uint64_t mask = sl_physical_address_mask(
		unit->physical_address_width_bits);
	if(((uint64_t)root_physical & ~mask) != 0) return -ERANGE;
	*out_low = (uint64_t)root_physical | UINT64_C(1);
	*out_high = ((uint64_t)domain_id << 8) | unit->context_aw;
	return 0;
}
