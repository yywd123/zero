#include <kernel/paging.h>

#include <utils/memutils.h>

#include "test.h"

static pgd_t pgd[PAGE_TABLE_ENTRIES] __attribute__((aligned(MEM_4K)));
static pud_t pud[PAGE_TABLE_ENTRIES] __attribute__((aligned(MEM_4K)));
static pmd_t pmd[PAGE_TABLE_ENTRIES] __attribute__((aligned(MEM_4K)));
static pte_t pte[PAGE_TABLE_ENTRIES] __attribute__((aligned(MEM_4K)));
static early_pagetable_test_region_t regions[PAGE_TABLE_ENTRIES];
static early_pagetable_test_range_t ranges[4];

bool early_pagetable_test(void) {
	memset(pgd, 0, sizeof(pgd));
	memset(pud, 0, sizeof(pud));
	memset(pmd, 0, sizeof(pmd));
	memset(pte, 0, sizeof(pte));

	pgd[0] = (uintptr_t)pud | PAGE_P | PAGE_NX;
	pud[0] = (uintptr_t)pmd | PAGE_P;
	pmd[0] = (uintptr_t)pte | PAGE_P;
	for(size_t i = 0; i < PAGE_TABLE_ENTRIES; ++i) {
		pte[i] = i * MEM_4K | PAGE_P | PAGE_PS;
		if(i & 1) pte[i] |= PAGE_RW | PAGE_US;
	}
	pmd[1] = MEM_2M | PAGE_P | PAGE_PS | BIT(12);

	size_t mapping_ranges = 0;
	size_t region_count = early_pagetable_test_collect(pgd, regions,
		TEST_ARRAY_SIZE(regions), ranges, TEST_ARRAY_SIZE(ranges),
		&mapping_ranges, 52);
	TEST_CHECK(region_count == 1);
	TEST_CHECK(mapping_ranges == 1);
	TEST_CHECK(ranges[0].physical_start == 0 && ranges[0].page_count == 1024);
	TEST_CHECK(regions[0].base == 0 && regions[0].page_count == 1024);
	TEST_CHECK(regions[0].cache_selector == 4 && regions[0].no_execute);

	pmd[1] = MEM_2M | PAGE_P | PAGE_PS;
	region_count = early_pagetable_test_collect(pgd, regions,
		TEST_ARRAY_SIZE(regions), ranges, TEST_ARRAY_SIZE(ranges),
		&mapping_ranges, 52);
	TEST_CHECK(region_count == 2);
	TEST_CHECK(mapping_ranges == 1);
	TEST_CHECK(regions[0].cache_selector == 4);
	TEST_CHECK(regions[1].cache_selector == 0);
	TEST_CHECK(regions[0].no_execute && regions[1].no_execute);

	uint64_t small_flags = early_pagetable_test_leaf_flags(7, true, false);
	uint64_t large_flags = early_pagetable_test_leaf_flags(7, true, true);
	TEST_CHECK((small_flags & (PAGE_WT | PAGE_CD | PAGE_PS | PAGE_NX))
		== (PAGE_WT | PAGE_CD | PAGE_PS | PAGE_NX));
	TEST_CHECK((small_flags & BIT(12)) == 0);
	TEST_CHECK((large_flags & (PAGE_WT | PAGE_CD | PAGE_NX | BIT(12)))
		== (PAGE_WT | PAGE_CD | PAGE_NX | BIT(12)));
	TEST_CHECK((large_flags & PAGE_PS) == 0);
	uint64_t leaf_entry = 0;
	TEST_CHECK(early_pagetable_test_2m_leaf(7, true, false, &leaf_entry));
	TEST_CHECK((leaf_entry & (PAGE_P | PAGE_RW | PAGE_PS | PAGE_WT | PAGE_CD
		| PAGE_PAT_LARGE | PAGE_NX))
		== (PAGE_P | PAGE_RW | PAGE_PS | PAGE_WT | PAGE_CD
			| PAGE_PAT_LARGE | PAGE_NX));
	TEST_CHECK(!early_pagetable_test_2m_leaf(7, true, true, &leaf_entry));

	pgd[0] |= BIT(52);
	region_count = early_pagetable_test_collect(pgd, regions,
		TEST_ARRAY_SIZE(regions), ranges, TEST_ARRAY_SIZE(ranges),
		&mapping_ranges, 52);
	TEST_CHECK(region_count == 2);
	pgd[0] |= BIT(48);
	region_count = early_pagetable_test_collect(pgd, regions,
		TEST_ARRAY_SIZE(regions), ranges, TEST_ARRAY_SIZE(ranges),
		&mapping_ranges, 48);
	TEST_CHECK(region_count == SIZE_MAX);

	pgd[0] = (uintptr_t)pud | PAGE_P | PAGE_NX;
	pmd[1] = 0;
	for(size_t i = 0; i < PAGE_TABLE_ENTRIES; ++i)
		pte[i] = i * MEM_4K | PAGE_P | ((i & 1) ? PAGE_WT : 0);
	region_count = early_pagetable_test_collect(pgd, regions,
		TEST_ARRAY_SIZE(regions), ranges, TEST_ARRAY_SIZE(ranges),
		&mapping_ranges, 52);
	TEST_CHECK(region_count == PAGE_TABLE_ENTRIES);
	TEST_CHECK(mapping_ranges == 1 && ranges[0].page_count == PAGE_TABLE_ENTRIES);
	pmd[1] = MEM_2M | PAGE_P | PAGE_PS | PAGE_CD;
	region_count = early_pagetable_test_collect(pgd, regions,
		TEST_ARRAY_SIZE(regions), ranges, TEST_ARRAY_SIZE(ranges),
		&mapping_ranges, 52);
	TEST_CHECK(region_count == SIZE_MAX);

	return true;
}
