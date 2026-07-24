#include <stdint.h>

#include <utils/memutils.h>

#include "test.h"

bool memutils_test(void) {
	uint8_t source[] = {0x10, 0x20, 0x30, 0x40, 0x50};
	uint8_t destination[] = {0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa};

	TEST_CHECK(memcpy(destination + 1, source, sizeof(source))
		== destination + 1);
	TEST_CHECK(destination[0] == 0xaa && destination[6] == 0xaa);
	TEST_CHECK(memcmp(destination + 1, source, sizeof(source)) == 0);
	TEST_CHECK(memcpy(destination, source, 0) == destination);

	uint8_t overlap_right[] = {0, 1, 2, 3, 4, 5, 6, 7};
	const uint8_t expected_right[] = {0, 1, 0, 1, 2, 3, 4, 5};
	TEST_CHECK(memmove(overlap_right + 2, overlap_right, 6) == overlap_right + 2);
	TEST_CHECK(memcmp(overlap_right, expected_right, sizeof(overlap_right)) == 0);

	uint8_t overlap_left[] = {0, 1, 2, 3, 4, 5, 6, 7};
	const uint8_t expected_left[] = {2, 3, 4, 5, 6, 7, 6, 7};
	TEST_CHECK(memmove(overlap_left, overlap_left + 2, 6) == overlap_left);
	TEST_CHECK(memcmp(overlap_left, expected_left, sizeof(overlap_left)) == 0);

	uint8_t filled[] = {0xcc, 0, 0, 0, 0, 0xcc};
	TEST_CHECK(memset(filled + 1, 0x5a, 4) == filled + 1);
	TEST_CHECK(filled[0] == 0xcc && filled[5] == 0xcc);
	for(size_t i = 1; i < 5; ++i) TEST_CHECK(filled[i] == 0x5a);

	const uint8_t lower[] = {0x00, 0x7f};
	const uint8_t higher[] = {0x00, 0x80};
	TEST_CHECK(memcmp(lower, higher, sizeof(lower)) < 0);
	TEST_CHECK(memcmp(higher, lower, sizeof(lower)) > 0);
	TEST_CHECK(memcmp(lower, higher, 1) == 0);

	uint8_t run[] = {2, 2, 2, 3, 3, 4};
	TEST_CHECK(memdiff(run, sizeof(run), 2) == 3);
	TEST_CHECK(memdiff(run + 3, 2, 3) == 2);
	TEST_CHECK(memdiff(run, sizeof(run), 9) == 0);
	TEST_CHECK(memdiff(run, 0, 2) == 0);

	return true;
}
