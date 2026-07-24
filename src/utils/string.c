#include <utils/string.h>
#include <utils/memutils.h>

#include <mm/kmalloc.h>

size_t strlen(const char *s) {
	size_t len = 0;
	while(*s++) len++;
	return len;
}

int strcmp(const char *s1, const char *s2) {
	while(*s1 && *s1 == *s2) s1++, s2++;
	return (uint8_t)*s1 - (uint8_t)*s2;
}

char *strdup(const char *str) {
	if(!str) return NULL;
	size_t len = strlen(str);
	if(len == SIZE_MAX) return NULL;
	char *new_str = kmalloc(len + 1, 0);
	if(!new_str) return NULL;

	memcpy(new_str, str, len);
	new_str[len] = 0;

	return new_str;
}
