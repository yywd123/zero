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

static bool boot_cmdline_is_space(char ch) {
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static bool boot_cmdline_is_key_char(char ch) {
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')
		|| (ch >= '0' && ch <= '9') || ch == '_' || ch == '.' || ch == '-';
}

int boot_cmdline_next_kv(const char *buffer, size_t length, size_t *offset,
	boot_cmdline_kv_t *out) {
	if(!buffer || !offset || !out || *offset > length) return -EINVAL;
	size_t cursor = *offset;
	while(cursor < length && boot_cmdline_is_space(buffer[cursor])) cursor++;
	if(cursor == length) {
		*offset = cursor;
		return 0;
	}
	size_t key_start = cursor;
	while(cursor < length && boot_cmdline_is_key_char(buffer[cursor])) cursor++;
	if(cursor == key_start || cursor >= length || buffer[cursor] != '=')
		return -EINVAL;
	size_t key_length = cursor - key_start;
	if(key_length > 64) return -E2BIG;
	cursor++;
	while(cursor < length && (buffer[cursor] == ' ' || buffer[cursor] == '\t'))
		cursor++;
	size_t value_start = cursor;
	while(cursor < length && buffer[cursor] != '\n') cursor++;
	size_t value_end = cursor;
	while(value_end > value_start
			&& (buffer[value_end - 1] == '\r' || buffer[value_end - 1] == ' '
				|| buffer[value_end - 1] == '\t'))
		value_end--;
	if(value_end - value_start > 4096) return -E2BIG;
	for(size_t index = value_start; index < value_end; ++index)
		if(buffer[index] == '\0' || (uint8_t)buffer[index] >= 0x80)
			return -EINVAL;
	out->key = &buffer[key_start];
	out->key_length = key_length;
	out->value = &buffer[value_start];
	out->value_length = value_end - value_start;
	*offset = cursor < length ? cursor + 1 : cursor;
	return 1;
}

int boot_cmdline_parse_uint(const char *value, size_t length,
	uint64_t *out_value) {
	if(!value || !length || !out_value) return -EINVAL;
	uint8_t base = 10;
	size_t start = 0;
	if(length > 2 && value[0] == '0'
			&& (value[1] == 'x' || value[1] == 'X')) {
		base = 16;
		start = 2;
		if(start == length) return -EINVAL;
	}
	uint64_t result = 0;
	for(size_t index = start; index < length; ++index) {
		char ch = value[index];
		uint8_t digit;
		if(ch >= '0' && ch <= '9') digit = (uint8_t)(ch - '0');
		else if(base == 16 && ch >= 'a' && ch <= 'f')
			digit = (uint8_t)(ch - 'a' + 10);
		else if(base == 16 && ch >= 'A' && ch <= 'F')
			digit = (uint8_t)(ch - 'A' + 10);
		else return -EINVAL;
		if(digit >= base || result > (UINT64_MAX - digit) / base)
			return -ERANGE;
		result = result * base + digit;
	}
	*out_value = result;
	return 0;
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
