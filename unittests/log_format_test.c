#include <third-party/nanoprintf.h>

#include "test.h"

bool log_format_test(void) {
	char output[32];
	int writeback = 0x12345678;
	/* Keep the format non-literal so the host compiler does not interpret %n. */
	const char disabled_writeback[] = "before%n-after";
	(void)npf_snprintf(output, sizeof(output), disabled_writeback, &writeback);
	TEST_CHECK(writeback == 0x12345678);

	const char unterminated[] = {'a', 'b', 'c', 'X'};
	int length = npf_snprintf(output, sizeof(output), "%.*s", 3, unterminated);
	TEST_CHECK(length == 3);
	TEST_CHECK(output[0] == 'a' && output[1] == 'b' && output[2] == 'c'
		&& output[3] == '\0');
	return true;
}
