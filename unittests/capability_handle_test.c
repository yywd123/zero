#include <stdint.h>

#include <kernel/capability.h>

#include "test.h"

bool capability_handle_test(void) {
	const struct {
		uint32_t slot;
		uint32_t generation;
	} cases[] = {
		{1, 1},
		{CAP_TABLE_MAX_SLOTS - 1, 7},
		{UINT32_MAX, CAP_GENERATION_MAX},
	};

	for(size_t i = 0; i < TEST_ARRAY_SIZE(cases); ++i) {
		cap_handle_t handle = cap_handle_make(cases[i].slot,
			cases[i].generation);
		TEST_CHECK(handle != CAP_HANDLE_INVALID);
		TEST_CHECK(cap_handle_slot(handle) == cases[i].slot);
		TEST_CHECK(cap_handle_generation(handle) == cases[i].generation);
	}

	TEST_CHECK(cap_handle_make(CAP_SLOT_INVALID, 1) == CAP_HANDLE_INVALID);
	TEST_CHECK(cap_handle_make(1, CAP_GENERATION_INVALID) == CAP_HANDLE_INVALID);
	TEST_CHECK(cap_handle_make(1, CAP_GENERATION_MAX + 1U)
		== CAP_HANDLE_INVALID);
	TEST_CHECK((int64_t)cap_handle_make(1, CAP_GENERATION_MAX) >= 0);
	TEST_CHECK(cap_handle_slot(CAP_HANDLE_INVALID) == CAP_SLOT_INVALID);
	TEST_CHECK(cap_handle_generation(CAP_HANDLE_INVALID)
		== CAP_GENERATION_INVALID);

	return true;
}
