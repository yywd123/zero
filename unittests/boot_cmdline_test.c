#include <utils/boot_cmdline.h>
#include <utils/encoding.h>
#include <utils/memutils.h>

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

	const char kv[] = "profile=active\niterations=09\ncfg.note=a=b\n";
	size_t offset = 0;
	boot_cmdline_kv_t record;
	TEST_CHECK(boot_cmdline_next_kv(kv, sizeof(kv) - 1, &offset,
		&record) == 1);
	TEST_CHECK(record.key_length == 7
		&& memcmp(record.key, "profile", 7) == 0
		&& record.value_length == 6
		&& memcmp(record.value, "active", 6) == 0);
	TEST_CHECK(boot_cmdline_next_kv(kv, sizeof(kv) - 1, &offset,
		&record) == 1);
	uint64_t unsigned_value = 0;
	TEST_CHECK(boot_cmdline_parse_uint(record.value, record.value_length,
		&unsigned_value) == 0 && unsigned_value == 9);
	TEST_CHECK(boot_cmdline_next_kv(kv, sizeof(kv) - 1, &offset,
		&record) == 1);
	TEST_CHECK(record.value_length == 3
		&& memcmp(record.value, "a=b", 3) == 0);
	TEST_CHECK(boot_cmdline_next_kv(kv, sizeof(kv) - 1, &offset,
		&record) == 0);
	TEST_CHECK(boot_cmdline_parse_uint("0x20", 4, &unsigned_value) == 0
		&& unsigned_value == 32);
	TEST_CHECK(boot_cmdline_parse_uint("0b1", 3, &unsigned_value) == -EINVAL);
	const char invalid_kv[] = "bad key=1\n";
	offset = 0;
	TEST_CHECK(boot_cmdline_next_kv(invalid_kv, sizeof(invalid_kv) - 1,
		&offset, &record) == -EINVAL);

	uint16_t ucs2[] = { 'A', 0x20ac };
	char utf8[4];
	TEST_CHECK(encoding_ucs2_to_utf8(ucs2, 2, NULL, INT32_MAX) == 4);
	TEST_CHECK(encoding_ucs2_to_utf8(ucs2, 2, utf8, 3) == -1);
	TEST_CHECK(encoding_ucs2_to_utf8(ucs2, 2, utf8, 4) == 4);
	TEST_CHECK((uint8_t)utf8[0] == 'A' && (uint8_t)utf8[1] == 0xe2
		&& (uint8_t)utf8[2] == 0x82 && (uint8_t)utf8[3] == 0xac);

	uint16_t lead_surrogate[] = { 0xd83d };
	uint16_t trail_surrogate[] = { 0xde00 };
	uint16_t surrogate_pair[] = { 0xd83d, 0xde00 };
	TEST_CHECK(encoding_ucs2_to_utf8(lead_surrogate, 1, NULL,
		INT32_MAX) == -1);
	TEST_CHECK(encoding_ucs2_to_utf8(trail_surrogate, 1, NULL,
		INT32_MAX) == -1);
	TEST_CHECK(encoding_ucs2_to_utf8(surrogate_pair, 2, NULL,
		INT32_MAX) == -1);

	return true;
}
