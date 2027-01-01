#include <kernel/vtd_allowing.h>

#include <utils/memutils.h>

#include "test.h"

#define FAKE_PAGE_BASE UINT64_C(0x200000)
#define FAKE_PAGE_COUNT 64U
#define FAKE_PAGE_SIZE 4096U

static _Alignas(4096) uint8_t fake_pages[FAKE_PAGE_COUNT][FAKE_PAGE_SIZE];
static unsigned fake_next_page;
static int fake_alloc_attempts;
static int fake_alloc_fail_at = -1;
static int fake_live_pages;
static int fake_freed_pages;
static int fake_bad_free;
static bool fake_page_live[FAKE_PAGE_COUNT];

static void reset_fake_pages(void) {
	fake_next_page = 0;
	fake_alloc_attempts = 0;
	fake_alloc_fail_at = -1;
	fake_live_pages = 0;
	fake_freed_pages = 0;
	fake_bad_free = 0;
	memset(fake_page_live, 0, sizeof(fake_page_live));
}

static int fake_allocate(void *private, uintptr_t *out_physical,
		void **out_virtual) {
	(void)private;
	int attempt = fake_alloc_attempts++;
	if(fake_alloc_fail_at >= 0 && attempt == fake_alloc_fail_at)
		return -ENOMEM;
	if(fake_next_page >= FAKE_PAGE_COUNT) return -ENOMEM;
	unsigned page = fake_next_page++;
	*out_physical = FAKE_PAGE_BASE + (uintptr_t)page * FAKE_PAGE_SIZE;
	*out_virtual = fake_pages[page];
	fake_page_live[page] = true;
	fake_live_pages++;
	return 0;
}

static void fake_free(void *private, uintptr_t physical, void *virtual_address) {
	(void)private;
	(void)virtual_address;
	if(physical < FAKE_PAGE_BASE
			|| ((physical - FAKE_PAGE_BASE) % FAKE_PAGE_SIZE) != 0
			|| ((physical - FAKE_PAGE_BASE) / FAKE_PAGE_SIZE)
				>= FAKE_PAGE_COUNT) {
		fake_bad_free = 1;
		return;
	}
	size_t index = (size_t)((physical - FAKE_PAGE_BASE) / FAKE_PAGE_SIZE);
	if(!fake_page_live[index]) {
		fake_bad_free = 1;
		return;
	}
	fake_page_live[index] = false;
	fake_live_pages--;
	fake_freed_pages++;
}

static uint64_t *fake_page(uintptr_t physical) {
	if(physical < FAKE_PAGE_BASE
			|| ((physical - FAKE_PAGE_BASE) % FAKE_PAGE_SIZE) != 0)
		return NULL;
	size_t index = (size_t)((physical - FAKE_PAGE_BASE) / FAKE_PAGE_SIZE);
	if(index >= FAKE_PAGE_COUNT) return NULL;
	return (uint64_t *)fake_pages[index];
}

static int bad_alloc_kind;
static int bad_free_count;
static int bad_allocate(void *private, uintptr_t *out_physical,
		void **out_virtual) {
	(void)private;
	switch(bad_alloc_kind) {
	case 0:
		*out_physical = 0;
		*out_virtual = fake_pages[0];
		break;
	case 1:
		*out_physical = FAKE_PAGE_BASE + 1;
		*out_virtual = fake_pages[0];
		break;
	case 2:
		*out_physical = UINT64_C(1) << 48;
		*out_virtual = fake_pages[0];
		break;
	case 3:
		*out_physical = UINT64_C(0x100000000);
		*out_virtual = fake_pages[0];
		break;
	default:
		*out_physical = FAKE_PAGE_BASE;
		*out_virtual = NULL;
		break;
	}
	return 0;
}
static void bad_free(void *private, uintptr_t physical,
		void *virtual_address) {
	(void)private;
	(void)physical;
	(void)virtual_address;
	bad_free_count++;
}

static void make_plan(vtd_activation_plan_t *plan, uint8_t levels) {
	memset(plan, 0, sizeof(*plan));
	plan->unit_count = 1;
	plan->units[0] = (vtd_unit_profile_t) {
		.segment = 0,
		.selected_agaw_bits = levels == 3 ? 39 : 48,
		.second_level_levels = levels,
		.context_aw = levels == 3 ? 1 : 2,
		.physical_address_width_bits = 48,
		.domain_count = 256,
		.blocked_domain_id = 1,
	};
	plan->tables[0] = (vtd_unit_table_plan_t) {
		.blocked_domain_id = 1,
		.selected_agaw_bits = levels == 3 ? 39 : 48,
		.second_level_levels = levels,
		.root_page_count = 1,
		.context_page_count = VTD_CONTEXT_TABLE_COUNT,
		.blocked_second_level_page_count = 1,
		.cover_all_requester_ids = true,
		.require_dma32_table_pages = true,
	};
}

static uintptr_t entry_address(uint64_t entry) {
	return (uintptr_t)(entry & UINT64_C(0x000ffffffffff000));
}

static bool sl_three_level_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, 3);
	reset_fake_pages();
	vtd_table_page_allocator_t allocator = {
		.allocate = fake_allocate,
		.free = fake_free,
	};
	vtd_sl_table_t table;
	TEST_CHECK(vtd_sl_table_init(&table, &plan, 0, &allocator) == 0);
	TEST_CHECK(table.page_count == 1 && table.mapping_count == 0);
	uintptr_t root = vtd_sl_table_root_physical(&table);
	TEST_CHECK(root == FAKE_PAGE_BASE);
	uint64_t *root_entries = fake_page(root);
	for(size_t i = 0; i < 512; ++i) TEST_CHECK(root_entries[i] == 0);

	const uintptr_t mapped = UINT64_C(0x30000000);
	TEST_CHECK(vtd_sl_table_map(&table, 0, mapped,
		DMA_IOVA_DIR_TO_DEVICE) == 0);
	TEST_CHECK(table.page_count == 3 && table.mapping_count == 1);
	TEST_CHECK(vtd_sl_table_map(&table, UINT64_C(0x1000), root,
		DMA_IOVA_DIR_BIDIRECTIONAL) == -EINVAL);
	TEST_CHECK(table.page_count == 3 && table.mapping_count == 1);
	uint64_t root_entry = root_entries[0];
	TEST_CHECK((root_entry & UINT64_C(0x3)) == 3);
	uintptr_t level2_physical = entry_address(root_entry);
	uint64_t *level2 = fake_page(level2_physical);
	uint64_t level2_entry = level2[0];
	TEST_CHECK((level2_entry & UINT64_C(0x3)) == 3);
	uintptr_t level1_physical = entry_address(level2_entry);
	uint64_t *level1 = fake_page(level1_physical);
	TEST_CHECK(level1[0] == ((uint64_t)mapped | UINT64_C(1)));

	uintptr_t translated = 0;
	dma_iova_direction_t direction = 0;
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated, &direction)
		== 0);
	TEST_CHECK(translated == mapped);
	TEST_CHECK(direction == DMA_IOVA_DIR_TO_DEVICE);
	TEST_CHECK(vtd_sl_table_map(&table, 0, mapped,
		DMA_IOVA_DIR_FROM_DEVICE) == -EEXIST);
	TEST_CHECK(table.page_count == 3 && table.mapping_count == 1);

	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == 0);
	TEST_CHECK(table.page_count == 3 && table.mapping_count == 0);
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated,
		&direction) == -ENOENT);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == -ENOENT);

	TEST_CHECK(vtd_sl_table_map(&table, 0, mapped,
		DMA_IOVA_DIR_FROM_DEVICE) == 0);
	TEST_CHECK(level1[0] == ((uint64_t)mapped | UINT64_C(2)));
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated,
		&direction) == 0);
	TEST_CHECK(direction == DMA_IOVA_DIR_FROM_DEVICE);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == 0);
	TEST_CHECK(vtd_sl_table_map(&table, 0, mapped,
		DMA_IOVA_DIR_BIDIRECTIONAL) == 0);
	TEST_CHECK(level1[0] == ((uint64_t)mapped | UINT64_C(3)));
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated,
		&direction) == 0);
	TEST_CHECK(direction == DMA_IOVA_DIR_BIDIRECTIONAL);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == 0);

	TEST_CHECK(vtd_sl_table_map(&table, 1, mapped,
		DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(vtd_sl_table_map(&table, UINT64_C(0x8000000000),
		mapped, DMA_IOVA_DIR_TO_DEVICE) == -ERANGE);
	TEST_CHECK(vtd_sl_table_map(&table, 0, mapped + 1,
		DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(vtd_sl_table_map(&table, 0, 0,
		DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(vtd_sl_table_map(&table, 0, UINT64_C(0x1000000000000),
		DMA_IOVA_DIR_TO_DEVICE) == -EINVAL);
	TEST_CHECK(vtd_sl_table_map(&table, 0, mapped,
		(dma_iova_direction_t)0) == -EINVAL);
	TEST_CHECK(vtd_sl_table_map(&table, 0, mapped,
		(dma_iova_direction_t)4) == -EINVAL);

	const uint64_t high_iova = UINT64_C(0x7fffff000);
	TEST_CHECK(vtd_sl_table_map(&table, high_iova, mapped,
		DMA_IOVA_DIR_TO_DEVICE) == 0);
	TEST_CHECK(vtd_sl_table_translate(&table, high_iova, &translated,
		&direction) == 0 && translated == mapped);
	TEST_CHECK(vtd_sl_table_unmap(&table, high_iova) == 0);

	uint64_t low = 0;
	uint64_t high = 0;
	TEST_CHECK(vtd_allowing_context_build(&plan.units[0], 2, root,
		&low, &high) == 0);
	TEST_CHECK(low == ((uint64_t)root | UINT64_C(1)));
	TEST_CHECK(high == ((UINT64_C(2) << 8) | UINT64_C(1)));
	TEST_CHECK(vtd_allowing_context_build(&plan.units[0], 0, root,
		&low, &high) == -EINVAL);
	TEST_CHECK(vtd_allowing_context_build(&plan.units[0], 1, root,
		&low, &high) == -EINVAL);
	TEST_CHECK(vtd_allowing_context_build(&plan.units[0], 256, root,
		&low, &high) == -EINVAL);
	TEST_CHECK(vtd_allowing_context_build(&plan.units[0], 2, root + 1,
		&low, &high) == -EINVAL);
	TEST_CHECK(vtd_allowing_context_build(&plan.units[0], 2,
		UINT64_C(0x1000000000000), &low, &high) == -ERANGE);
	vtd_unit_profile_t bad_unit = plan.units[0];
	bad_unit.context_aw = 3;
	TEST_CHECK(vtd_allowing_context_build(&bad_unit, 2, root,
		&low, &high) == -EINVAL);

	int live_before_destroy = fake_live_pages;
	vtd_sl_table_destroy(&table);
	TEST_CHECK(table.page_count == 0 && table.mapping_count == 0);
	TEST_CHECK(vtd_sl_table_root_physical(&table) == 0);
	TEST_CHECK(fake_live_pages == 0);
	TEST_CHECK(fake_freed_pages == live_before_destroy);
	TEST_CHECK(fake_bad_free == 0);
	vtd_sl_table_destroy(&table);
	TEST_CHECK(fake_live_pages == 0);
	return true;
}

static bool sl_four_level_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, 4);
	reset_fake_pages();
	vtd_table_page_allocator_t allocator = {
		.allocate = fake_allocate,
		.free = fake_free,
	};
	vtd_sl_table_t table;
	TEST_CHECK(vtd_sl_table_init(&table, &plan, 0, &allocator) == 0);
	uintptr_t root = vtd_sl_table_root_physical(&table);
	const uintptr_t mapped_a = UINT64_C(0x40000000);
	const uintptr_t mapped_b = UINT64_C(0x40001000);
	TEST_CHECK(vtd_sl_table_map(&table, 0, mapped_a,
		DMA_IOVA_DIR_TO_DEVICE) == 0);
	TEST_CHECK(table.page_count == 4);
	TEST_CHECK(vtd_sl_table_map(&table, UINT64_C(0x1000), mapped_b,
		DMA_IOVA_DIR_FROM_DEVICE) == 0);
	TEST_CHECK(table.page_count == 4 && table.mapping_count == 2);

	uint64_t *level4 = fake_page(root);
	uint64_t *level3 = fake_page(entry_address(level4[0]));
	uint64_t *level2 = fake_page(entry_address(level3[0]));
	uint64_t *level1 = fake_page(entry_address(level2[0]));
	TEST_CHECK(level1[0] == ((uint64_t)mapped_a | UINT64_C(1)));
	TEST_CHECK(level1[1] == ((uint64_t)mapped_b | UINT64_C(2)));
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == 0);
	uintptr_t translated = 0;
	dma_iova_direction_t direction = 0;
	TEST_CHECK(vtd_sl_table_translate(&table, UINT64_C(0x1000),
		&translated, &direction) == 0);
	TEST_CHECK(translated == mapped_b);
	TEST_CHECK(direction == DMA_IOVA_DIR_FROM_DEVICE);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == -ENOENT);
	TEST_CHECK(vtd_sl_table_unmap(&table, UINT64_C(0x1000)) == 0);

	const uint64_t high_iova = UINT64_C(0xfffffffff000);
	TEST_CHECK(vtd_sl_table_map(&table, high_iova, mapped_a,
		DMA_IOVA_DIR_BIDIRECTIONAL) == 0);
	TEST_CHECK(vtd_sl_table_translate(&table, high_iova, &translated,
		&direction) == 0 && translated == mapped_a
		&& direction == DMA_IOVA_DIR_BIDIRECTIONAL);
	TEST_CHECK(vtd_sl_table_unmap(&table, high_iova) == 0);
	TEST_CHECK(vtd_sl_table_map(&table, UINT64_C(0x1000000000000),
		mapped_a, DMA_IOVA_DIR_TO_DEVICE) == -ERANGE);

	uint64_t low = 0;
	uint64_t high = 0;
	TEST_CHECK(vtd_allowing_context_build(&plan.units[0], 2, root,
		&low, &high) == 0);
	TEST_CHECK(high == ((UINT64_C(2) << 8) | UINT64_C(2)));
	vtd_sl_table_destroy(&table);
	TEST_CHECK(fake_live_pages == 0);
	return true;
}

static bool sl_failure_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, 3);
	vtd_table_page_allocator_t allocator = {
		.allocate = fake_allocate,
		.free = fake_free,
	};
	vtd_sl_table_t table;

	reset_fake_pages();
	fake_alloc_fail_at = 0;
	TEST_CHECK(vtd_sl_table_init(&table, &plan, 0, &allocator) == -ENOMEM);
	TEST_CHECK(table.page_count == 0 && fake_live_pages == 0);

	reset_fake_pages();
	TEST_CHECK(vtd_sl_table_init(&table, &plan, 0, &allocator) == 0);
	fake_alloc_fail_at = fake_alloc_attempts;
	TEST_CHECK(vtd_sl_table_map(&table, 0, UINT64_C(0x30000000),
		DMA_IOVA_DIR_TO_DEVICE) == -ENOMEM);
	TEST_CHECK(table.page_count == 1 && fake_live_pages == 1);
	TEST_CHECK(fake_page(FAKE_PAGE_BASE)[0] == 0);
	vtd_sl_table_destroy(&table);
	TEST_CHECK(fake_live_pages == 0);

	reset_fake_pages();
	TEST_CHECK(vtd_sl_table_init(&table, &plan, 0, &allocator) == 0);
	fake_alloc_fail_at = fake_alloc_attempts + 1;
	TEST_CHECK(vtd_sl_table_map(&table, 0, UINT64_C(0x30000000),
		DMA_IOVA_DIR_TO_DEVICE) == -ENOMEM);
	TEST_CHECK(table.page_count == 1 && fake_live_pages == 1);
	TEST_CHECK(table.mapping_count == 0);
	TEST_CHECK(fake_page(FAKE_PAGE_BASE)[0] == 0);
	vtd_sl_table_destroy(&table);
	TEST_CHECK(fake_live_pages == 0);

	reset_fake_pages();
	TEST_CHECK(vtd_sl_table_init(&table, &plan, 0, &allocator) == 0);
	TEST_CHECK(vtd_sl_table_map(&table, 0, UINT64_C(0x30000000),
		DMA_IOVA_DIR_TO_DEVICE) == 0);
	uint64_t *root_entries = fake_page(FAKE_PAGE_BASE);
	root_entries[0] |= UINT64_C(0x80);
	uintptr_t translated = 0;
	dma_iova_direction_t direction = 0;
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated,
		&direction) == -EIO);
	TEST_CHECK(vtd_sl_table_map(&table, UINT64_C(0x1000),
		UINT64_C(0x30001000), DMA_IOVA_DIR_TO_DEVICE) == -EIO);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == -EIO);
	root_entries[0] &= ~UINT64_C(0x80);
	uint64_t *level2 = fake_page(entry_address(root_entries[0]));
	uint64_t *level1 = fake_page(entry_address(level2[0]));

	uint64_t root_saved = root_entries[0];
	root_entries[0] = (uint64_t)FAKE_PAGE_BASE | UINT64_C(3);
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated,
		&direction) == -EIO);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == -EIO);
	TEST_CHECK(vtd_sl_table_map(&table, UINT64_C(0x1000),
		UINT64_C(0x30001000), DMA_IOVA_DIR_TO_DEVICE) == -EIO);
	root_entries[0] = root_saved;

	uint64_t level2_saved = level2[0];
	level2[0] = (uint64_t)FAKE_PAGE_BASE | UINT64_C(3);
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated,
		&direction) == -EIO);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == -EIO);
	level2[0] = level2_saved;

	uint64_t leaf_saved = level1[0];
	level1[0] = (uint64_t)entry_address(level2[0]) | UINT64_C(1);
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated,
		&direction) == -EIO);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == -EIO);
	level1[0] = leaf_saved;

	level1[0] |= UINT64_C(0x10);
	TEST_CHECK(vtd_sl_table_translate(&table, 0, &translated,
		&direction) == -EIO);
	TEST_CHECK(vtd_sl_table_map(&table, 0, UINT64_C(0x30001000),
		DMA_IOVA_DIR_TO_DEVICE) == -EIO);
	TEST_CHECK(vtd_sl_table_unmap(&table, 0) == -EIO);
	TEST_CHECK(level1[0] != 0);
	vtd_sl_table_destroy(&table);
	TEST_CHECK(fake_live_pages == 0);
	TEST_CHECK(fake_bad_free == 0);

	vtd_sl_table_t invalid;
	make_plan(&plan, 3);
	plan.tables[0].selected_agaw_bits = 48;
	TEST_CHECK(vtd_sl_table_init(&invalid, &plan, 0, &allocator)
		== -EINVAL);
	TEST_CHECK(vtd_sl_table_init(&invalid, &plan, 1, &allocator)
		== -EINVAL);
	TEST_CHECK(vtd_sl_table_init(NULL, &plan, 0, &allocator) == -EINVAL);
	TEST_CHECK(vtd_sl_table_init(&invalid, &plan, 0, NULL) == -EINVAL);
	make_plan(&plan, 3);
	vtd_table_page_allocator_t bad = {
		.allocate = bad_allocate,
		.free = bad_free,
	};
	for(bad_alloc_kind = 0; bad_alloc_kind < 5; ++bad_alloc_kind) {
		bad_free_count = 0;
		TEST_CHECK(vtd_sl_table_init(&invalid, &plan, 0, &bad)
			== (bad_alloc_kind == 3 ? -ERANGE : -EINVAL));
		TEST_CHECK(bad_free_count == 1);
		TEST_CHECK(invalid.page_count == 0);
	}
	uint64_t low = 0;
	uint64_t high = 0;
	vtd_unit_profile_t no_domains = plan.units[0];
	no_domains.domain_count = 0;
	TEST_CHECK(vtd_allowing_context_build(&no_domains, 2,
		FAKE_PAGE_BASE, &low, &high) == -EINVAL);
	vtd_unit_profile_t no_width = plan.units[0];
	no_width.physical_address_width_bits = 0;
	TEST_CHECK(vtd_allowing_context_build(&no_width, 2,
		FAKE_PAGE_BASE, &low, &high) == -EINVAL);
	vtd_unit_profile_t too_wide = plan.units[0];
	too_wide.physical_address_width_bits = 53;
	TEST_CHECK(vtd_allowing_context_build(&too_wide, 2,
		FAKE_PAGE_BASE, &low, &high) == -EINVAL);

	make_plan(&plan, 4);
	for(int fail_offset = 0; fail_offset < 3; ++fail_offset) {
		reset_fake_pages();
		TEST_CHECK(vtd_sl_table_init(&table, &plan, 0,
			&allocator) == 0);
		fake_alloc_fail_at = fake_alloc_attempts + fail_offset;
		TEST_CHECK(vtd_sl_table_map(&table, 0,
			UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE)
			== -ENOMEM);
		TEST_CHECK(table.page_count == 1 && table.mapping_count == 0);
		TEST_CHECK(fake_live_pages == 1);
		TEST_CHECK(fake_page(FAKE_PAGE_BASE)[0] == 0);
		vtd_sl_table_destroy(&table);
		TEST_CHECK(fake_live_pages == 0);
		TEST_CHECK(fake_bad_free == 0);
	}
	vtd_sl_table_destroy(&invalid);
	return true;
}

bool vtd_allowing_test(void) {
	return sl_three_level_test()
		&& sl_four_level_test()
		&& sl_failure_test();
}
