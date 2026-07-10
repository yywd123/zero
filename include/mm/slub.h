#pragma once

#include <utils/list.h>
#include <utils/lock.h>
#include <mm/buddy.h>

#define SLUB_DMA   BIT(0)
#define SLUB_DMA32 BIT(1)

typedef list_node_t slub_object_t;

typedef struct slub_cache_t {
	spinlock_t lock;

	uint16_t align;

	uint16_t object_size;
	uint16_t actual_size;

	uint16_t objects_per_slub;
	list_node_t slub_list;

	uint8_t zone;

	void (*ctor)(struct slub_cache_t *, void *);
	void (*dtor)(struct slub_cache_t *, void *);
} slub_cache_t;

#define SLUB_SMALL_OBJECT_MAXSIZE (512)
#define SLUB_SMALL_OBJECT_AREA_SIZE (0x1000)
#define SLUB_LARGE_OBJECTS_PER_AREA (8)
#define SLUB_MIN_OBJECT_SIZE (sizeof(slub_object_t))
#define SLUB_MAX_OBJECT_SIZE (32768)

void slub_init();

void *slub_allocate(slub_cache_t *cache);
void  slub_free(void *obj);
slub_cache_t *slub_create_cache(uint16_t object_size, uint16_t align, uint8_t buddy_zone,
								void (*ctor)(slub_cache_t *, void *),
								void (*dtor)(slub_cache_t *, void *));


void slub_dump_cache(slub_cache_t *cache);