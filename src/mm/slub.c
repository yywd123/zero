#include <mm/slub.h>

#include <utils/memutils.h>
#include <utils/math_helper.h>
#include <utils/debug.h>

static slub_cache_t internal_cache = {
		.align = 8,
		.object_size = sizeof(slub_cache_t),
		.actual_size =
				math_roundup_const(sizeof(slub_cache_t) + sizeof(slub_object_t), 8),
		.objects_per_area = 1,
};

void *slub_allocate(slub_cache_t *cache) {
	assert(cache != NULL);
	spinlock_acquire(&cache->lock);

	slub_area_t *area = &cache->area_list;
	while(area) { }

	spinlock_release(&cache->lock);

	return NULL;
}

slub_cache_t *slub_create_cache(uint16_t object_size, uint16_t align,
																void (*ctor)(slub_cache_t *, void *),
																void (*dtor)(slub_cache_t *, void *)) {
	slub_cache_t *new_cache = slub_allocate(&internal_cache);
	if(!new_cache) {
		panic("slub_create_cache: failed to allocate space for new slub cache");
	}

	memset(new_cache, 0, sizeof(slub_cache_t));
	new_cache->align = align;
	new_cache->object_size = object_size;
	new_cache->actual_size =
			math_roundup(object_size + sizeof(slub_object_t), align);
	new_cache->objects_per_area =
			object_size > SLUB_SMALL_OBJECT_MAXSIZE ?
					SLUB_LARGE_OBJECTS_PER_AREA :
					SLUB_SMALL_OBJECT_AREA_SIZE / new_cache->actual_size;
	new_cache->ctor = ctor;
	new_cache->dtor = dtor;

	return new_cache;
}