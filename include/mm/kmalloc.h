#pragma once

#include <mm/slub.h>

void kmalloc_init(void);

slub_cache_t *kmalloc_get_cache(uint16_t min_size, uint8_t flags);

void *kmalloc(uint16_t size, uint8_t flags);
void kfree(void *p);