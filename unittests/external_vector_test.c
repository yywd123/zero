#include <kernel/external_vector.h>

#include "test.h"

bool external_vector_test(void) {
	external_vector_test_reset();
	uint8_t vectors[EXTERNAL_VECTOR_DYNAMIC_LAST
		- EXTERNAL_VECTOR_DYNAMIC_FIRST + 1U];
	for(size_t i = 0; i < TEST_ARRAY_SIZE(vectors); i++) {
		TEST_CHECK(external_vector_allocate(&vectors[i]) == 0);
		TEST_CHECK(vectors[i] >= EXTERNAL_VECTOR_DYNAMIC_FIRST
			&& vectors[i] <= EXTERNAL_VECTOR_DYNAMIC_LAST);
		for(size_t previous = 0; previous < i; previous++)
			TEST_CHECK(vectors[previous] != vectors[i]);
	}
	uint8_t exhausted;
	TEST_CHECK(external_vector_allocate(&exhausted) == -ENOSPC);
	external_vector_test_fail_release_once(-EIO);
	TEST_CHECK(external_vector_cancel(vectors[7]) == -EIO);
	TEST_CHECK(external_vector_cancel(vectors[7]) == 0);
	TEST_CHECK(external_vector_cancel(vectors[7]) == -ENOENT);
	TEST_CHECK(external_vector_allocate(&exhausted) == 0
		&& exhausted == vectors[7]);
	TEST_CHECK(external_vector_retire(exhausted) == 0);
	TEST_CHECK(external_vector_allocate(&exhausted) == -ENOSPC);
	TEST_CHECK(external_vector_cancel(0x20) == -EINVAL);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(vectors); i++)
		if(vectors[i] != vectors[7])
			TEST_CHECK(external_vector_cancel(vectors[i]) == 0);
	return true;
}
