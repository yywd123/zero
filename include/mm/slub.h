#pragma once

#include <utils/list.h>
#include <utils/lock.h>

typedef struct {
	uint64_t magic;
	uint8_t obj[0];
} slub_object_t;

typedef struct {
	list_node_t node;
	uintptr_t base;
} slub_area_t;

typedef struct slub_cache_t {
	spinlock_t lock;

	uint16_t align;

	uint16_t object_size;
	uint16_t actual_size;

	uint16_t objects_per_area;
	slub_area_t area_list;

	void (*ctor)(struct slub_cache_t *, void *);
	void (*dtor)(struct slub_cache_t *, void *);
} slub_cache_t;

#define SLUB_SMALL_OBJECT_MAXSIZE (256)
#define SLUB_SMALL_OBJECT_AREA_SIZE (0x1000 - sizeof(slub_area_t))
#define SLUB_LARGE_OBJECTS_PER_AREA (8)
