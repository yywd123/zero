#include <stdint.h>

#include <utils/sort.h>

#include "test.h"

static bool int_gt(const void *left, const void *right) {
	return *(const int32_t *)left > *(const int32_t *)right;
}

static bool array_equals(const int32_t *actual, const int32_t *expected,
	size_t count) {
	for(size_t i = 0; i < count; ++i) {
		if(actual[i] != expected[i]) return false;
	}
	return true;
}

bool sort_test(void) {
	int32_t ascending[] = {5, 1, 4, 2, 8, 0, 2};
	const int32_t ascending_expected[] = {0, 1, 2, 2, 4, 5, 8};
	sort(ascending, TEST_ARRAY_SIZE(ascending), sizeof(ascending[0]), false,
		int_gt);
	TEST_CHECK(array_equals(ascending, ascending_expected,
		TEST_ARRAY_SIZE(ascending)));

	int32_t descending[] = {5, 1, 4, 2, 8, 0, 2};
	const int32_t descending_expected[] = {8, 5, 4, 2, 2, 1, 0};
	sort(descending, TEST_ARRAY_SIZE(descending), sizeof(descending[0]), true,
		int_gt);
	TEST_CHECK(array_equals(descending, descending_expected,
		TEST_ARRAY_SIZE(descending)));

	int32_t already_sorted[] = {-3, -1, 0, 7};
	const int32_t already_sorted_expected[] = {-3, -1, 0, 7};
	sort(already_sorted, TEST_ARRAY_SIZE(already_sorted),
		sizeof(already_sorted[0]), false, int_gt);
	TEST_CHECK(array_equals(already_sorted, already_sorted_expected,
		TEST_ARRAY_SIZE(already_sorted)));

	return true;
}
