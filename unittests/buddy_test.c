#include <stdint.h>

#include <mm/buddy.h>
#include <mm/vmem.h>

#include "test.h"

static bool order_can_cover(uint64_t pfn, uint64_t pages_left, int order) {
	uint64_t page_count = 1ull << order;
	if(page_count > pages_left || (pfn & (page_count - 1)) != 0) return false;
	return buddy_calc_pfn_zone_id(pfn, order) != ZONE_INVALID;
}

static bool decomposition_is_valid(uint64_t start_pfn, uint64_t page_count) {
	uint64_t pfn = start_pfn;
	uint64_t pages_left = page_count;

	while(pages_left != 0) {
		int order = buddy_get_easiest_order(pfn << MEM_4KSHIFT, pages_left);
		TEST_CHECK(order >= 0 && order <= BUDDY_MAX_ORDER);
		TEST_CHECK(order_can_cover(pfn, pages_left, order));
		if(order < BUDDY_MAX_ORDER)
			TEST_CHECK(!order_can_cover(pfn, pages_left, order + 1));

		uint64_t block_pages = 1ull << order;
		pfn += block_pages;
		pages_left -= block_pages;
	}

	TEST_CHECK(pfn == start_pfn + page_count);
	return true;
}

bool buddy_test(void) {
	const struct {
		uint64_t start_pfn;
		uint64_t page_count;
	} regions[] = {
		{0, 1},
		{0, 1ull << (BUDDY_MAX_ORDER + 1)},
		{1, 1023},
		{0x12345, 1000},
		{(ZONE_DMA_LIMIT >> MEM_4KSHIFT) - 3, 9},
		{(ZONE_DMA32_LIMIT >> MEM_4KSHIFT) - 5, 12},
		{ZONE_DMA32_LIMIT >> MEM_4KSHIFT, 5000},
	};

	for(size_t i = 0; i < TEST_ARRAY_SIZE(regions); ++i)
		TEST_CHECK(decomposition_is_valid(regions[i].start_pfn,
			regions[i].page_count));

	for(uint64_t pages = 0; pages <= (1ull << BUDDY_MAX_ORDER); ++pages) {
		int order = buddy_get_suitable_order(pages);
		TEST_CHECK(order >= 0 && order <= BUDDY_MAX_ORDER);
		TEST_CHECK((1ull << order) >= pages);
		if(order > 0) TEST_CHECK((1ull << (order - 1)) < pages);
	}
	TEST_CHECK(buddy_get_suitable_order(1ull << (BUDDY_MAX_ORDER + 1))
		== -E2BIG);
	TEST_CHECK(buddy_get_suitable_order(UINT64_MAX) == -E2BIG);

	return true;
}
