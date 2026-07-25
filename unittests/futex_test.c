#include <kernel/futex.h>

#include "test.h"

bool futex_test(void) {
	TEST_CHECK(FUTEX_BUCKET_COUNT != 0
		&& (FUTEX_BUCKET_COUNT & (FUTEX_BUCKET_COUNT - 1)) == 0);
	TEST_CHECK(futex_test_key_equal(1, 0x10000, 1, 0x10000));
	TEST_CHECK(!futex_test_key_equal(1, 0x10000, 2, 0x10000));
	TEST_CHECK(!futex_test_key_equal(1, 0x10000, 1, 0x10004));
	TEST_CHECK(futex_test_hash(1, 0x10000) < FUTEX_BUCKET_COUNT);
	TEST_CHECK(futex_test_hash(UINT64_C(0x100000001), 0x10000)
		< FUTEX_BUCKET_COUNT);
	return true;
}
