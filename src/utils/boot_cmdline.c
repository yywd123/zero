#include <utils/boot_cmdline.h>

const char *boot_cmdline_lookup(const char *load_options, const char *key) {
	if(!load_options || !key || !*key) return NULL;

	while(*load_options) {
		while(*load_options == ' ') ++load_options;
		if(!*load_options) return NULL;

		const char *k = key;
		const char *p = load_options;
		while(*p && *p == *k) {
			++p;
			++k;
		}

		if(!*k && (!*p || *p == ' ' || *p == '=')) {
			if(*p == '=') ++p;
			return p;
		}

		while(*load_options && *load_options != ' ') ++load_options;
	}

	return NULL;
}

bool boot_cmdline_peek(const char *s, const char *prefix) {
	if(!s || !prefix) return false;

	while(*prefix) {
		if(*s != *prefix) return false;
		++s;
		++prefix;
	}
	return true;
}

bool boot_cmdline_consume_prefix(const char **s, const char *prefix) {
	if(!s || !*s || !prefix) return false;

	const char *p = *s;
	const char *q = prefix;
	while(*q) {
		if(*p != *q) return false;
		++p;
		++q;
	}
	*s = p;
	return true;
}

int boot_cmdline_parse_int(const char **s, int64_t *out_value) {
	if(!out_value) return -EINVAL;
	*out_value = 0;
	if(!s || !*s) return -EINVAL;

	const char *p = *s;
	bool negative = false;
	if(*p == '-' || *p == '+') {
		negative = *p == '-';
		p++;
	}
	if(*p < '0' || *p > '9') return -EINVAL;

	uint64_t limit = negative ? (uint64_t)INT64_MAX + 1 : INT64_MAX;
	uint64_t value = 0;
	while(*p >= '0' && *p <= '9') {
		uint64_t digit = (uint8_t)(*p - '0');
		if(value > (limit - digit) / 10) return -ERANGE;
		value = value * 10 + digit;
		p++;
	}

	if(negative) {
		*out_value = value == (uint64_t)INT64_MAX + 1
			? INT64_MIN : -(int64_t)value;
	} else {
		*out_value = (int64_t)value;
	}
	*s = p;
	return 0;
}
