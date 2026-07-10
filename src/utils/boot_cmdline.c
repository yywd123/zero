#include <utils/boot_cmdline.h>
#include <utils/string.h>

const char *boot_cmdline_lookup(const char *load_options, const char *key) {
	if(!load_options) return NULL;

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

int64_t boot_cmdline_parse_int(const char **s) {
	return atoll(s);
}
