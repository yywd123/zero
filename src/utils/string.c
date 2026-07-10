#include <utils/string.h>
#include <utils/memutils.h>

#include <mm/kmalloc.h>

int strlen(const char *s) {
	int len = 0;
	while(*s++) len++;
	return len;
}

int strcmp(const char *s1, const char *s2) {
	while(*s1 && *s1 == *s2) s1++, s2++;
	return (uint8_t)*s1 - (uint8_t)*s2;
}

int64_t atoll(const char **s) {
	const char *p = *s;
	int64_t n = 0;
	int sign = 1;

	if(*p == '-' || *p == '+') {
		p++;
		sign = (*p == '-') ? -1 : 1;
	}

	while(*p >= '0' && *p <= '9') n = n * 10 + *p++ - '0';

	*s = p;
	return n * sign;
}

char *strdup(const char *str) {
	size_t len = strlen(str);
	char *new_str = kmalloc(len + 1, 0);
	
	memcpy(new_str, str, len);
	new_str[len] = 0;

	return new_str;
}