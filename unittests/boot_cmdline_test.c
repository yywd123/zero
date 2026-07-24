#include <utils/boot_cmdline.h>
#include <utils/encoding.h>

#include "test.h"

bool boot_cmdline_test(void) {
	const char *options = "debug smp=4 limit=-9223372036854775808";
	TEST_CHECK(boot_cmdline_lookup(options, "debug") != NULL);
	TEST_CHECK(*boot_cmdline_lookup(options, "smp") == '4');
	TEST_CHECK(boot_cmdline_lookup(options, "missing") == NULL);
	TEST_CHECK(boot_cmdline_lookup(options, NULL) == NULL);
	TEST_CHECK(boot_cmdline_lookup(options, "") == NULL);

	const char *p = "+9223372036854775807x";
	int64_t value = 0;
	TEST_CHECK(boot_cmdline_parse_int(&p, &value) == 0);
	TEST_CHECK(value == INT64_MAX);
	TEST_CHECK(*p == 'x');

	p = "-9223372036854775808 ";
	TEST_CHECK(boot_cmdline_parse_int(&p, &value) == 0);
	TEST_CHECK(value == INT64_MIN);
	TEST_CHECK(*p == ' ');

	p = "9223372036854775808";
	const char *start = p;
	value = 7;
	TEST_CHECK(boot_cmdline_parse_int(&p, &value) == -ERANGE);
	TEST_CHECK(p == start);
	TEST_CHECK(value == 0);

	p = "-9223372036854775809";
	start = p;
	TEST_CHECK(boot_cmdline_parse_int(&p, &value) == -ERANGE);
	TEST_CHECK(p == start);

	p = "+x";
	start = p;
	TEST_CHECK(boot_cmdline_parse_int(&p, &value) == -EINVAL);
	TEST_CHECK(p == start);
	value = 7;
	TEST_CHECK(boot_cmdline_parse_int(NULL, &value) == -EINVAL);
	TEST_CHECK(value == 0);
	TEST_CHECK(boot_cmdline_parse_int(&p, NULL) == -EINVAL);

	uint16_t utf16[] = { 'A', 0xd83d, 0xde00 };
	char utf8[5];
	TEST_CHECK(encoding_ucs2_to_utf8(utf16, 3, NULL, INT32_MAX) == 5);
	TEST_CHECK(encoding_ucs2_to_utf8(utf16, 3, utf8, 4) == -1);
	TEST_CHECK(encoding_ucs2_to_utf8(utf16, 3, utf8, 5) == 5);
	TEST_CHECK((uint8_t)utf8[0] == 'A' && (uint8_t)utf8[1] == 0xf0
		&& (uint8_t)utf8[2] == 0x9f && (uint8_t)utf8[3] == 0x98
		&& (uint8_t)utf8[4] == 0x80);

	return true;
}
