#include <kernel/string_alloc.h>

#include <mm/kmalloc.h>
#include <utils/memutils.h>
#include <utils/string.h>

char *kernel_strdup(const char *str) {
	if(!str) return NULL;
	size_t length = strlen(str);
	if(length == SIZE_MAX) return NULL;
	char *copy = kmalloc(length + 1, 0);
	if(!copy) return NULL;
	memcpy(copy, str, length);
	copy[length] = 0;
	return copy;
}
