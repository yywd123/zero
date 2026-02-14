#include <mm/slub.h>
#include <mm/buddy.h>
#include <mm/vmem.h>

#include <utils/memutils.h>
#include <utils/math_helper.h>
#include <utils/debug.h>

static slub_cache_t internal_cache = {
		.align = 8,
		.object_size = sizeof(slub_cache_t),
		.actual_size =
				math_roundup_const(sizeof(slub_cache_t) + sizeof(slub_object_t), 8),
		.objects_per_slub =
				SLUB_SMALL_OBJECT_AREA_SIZE
				/ math_roundup_const(sizeof(slub_cache_t) + sizeof(slub_object_t), 8),
};

void slub_dump(page_t *slub) {
	serial_printf("slub_dump: slub[%p]=>%p has %d free objects\n", slub,
								(void *)vmem_higher_half_from_page(slub),
								slub->slub_priv.freeobjs);
}

static int slub_calc_slub_order(uint16_t actual_size) {
	if(actual_size <= SLUB_SMALL_OBJECT_MAXSIZE) return 0;

	size_t base_size = actual_size * SLUB_LARGE_OBJECTS_PER_AREA;
	return buddy_get_suitable_order(math_roundup(base_size, MEM_4K));
}

static int slub_calc_large_obj_per_slub(uint16_t actual_size) {
	int order = slub_calc_slub_order(actual_size);

	return (MEM_4K << order) / actual_size;
}

static void slub_init_slub_page(slub_cache_t *cache, page_t *slub) {
	slub->flags |= PG_SLUB;
	slub->slub_priv.freeobjs = cache->objects_per_slub;
	list_init(&slub->slub_priv.node);
	list_init(&slub->slub_priv.obj_list);

	uintptr_t base = vmem_higher_half_from_page(slub);

	for(uint16_t i = 0; i < cache->objects_per_slub; i++) {
		slub_object_t *obj =
				ptr_index(slub_object_t *, base, cache->actual_size, i);

		list_init(obj);
		list_append(&slub->slub_priv.obj_list, obj);
	}
}

static page_t *slub_extend_cache(slub_cache_t *cache) {
	page_t *slub = NULL;

	if(cache->actual_size <= SLUB_SMALL_OBJECT_MAXSIZE) {
		slub = buddy_alloc(ZONE_NORMAL, 0);
		if(!slub) panic("slub_extend_cache: failed to allocate new slub");
	} else {
		slub = buddy_alloc(ZONE_NORMAL, slub_calc_slub_order(cache->actual_size));
		if(!slub)
			panic("slub_extend_cache: failed to allocate new slub(largeobj_slub)");
	}

	slub_init_slub_page(cache, slub);
	list_prepend(&cache->slub_list, &slub->slub_priv.node);

	// debug_msg("slub_extend_cache: slub[%p] added to cache[%p]", slub,
	// 							cache);
	slub_dump(slub);

	return slub;
}

static void *slub_acquire_obj(page_t *slub) {
	slub_object_t *obj = list_pop(&slub->slub_priv.obj_list);
	if(obj) --slub->slub_priv.freeobjs;

	return obj;
}

void *slub_allocate(slub_cache_t *cache) {
	assert(cache != NULL);
	spinlock_acquire(&cache->lock);

	slub_object_t *obj = NULL;
	page_t *slub = NULL;

	list_for_each_entry(slub, &cache->slub_list, slub_priv.node) {
		obj = slub_acquire_obj(slub);
		if(obj) goto end;
	}

	slub = slub_extend_cache(cache);
	if(slub) obj = slub_acquire_obj(slub);

end:
	spinlock_release(&cache->lock);

	if(obj && cache->ctor) cache->ctor(cache, obj);
	return (void *)obj;
}

void slub_free(slub_cache_t *cache, void *obj) {
	slub_object_t *sobj = (slub_object_t *)obj;
	uintptr_t addr = (uintptr_t)sobj;

	spinlock_acquire(&cache->lock);

	page_t *slub = NULL;

	list_for_each_entry(slub, &cache->slub_list, slub_priv.node) {
		// debug_msg("slub_free: slub pfn=%ld", slub - __mem_map);
		pmem_page_to_pfn(slub);
		uintptr_t base = vmem_higher_half_from_page(slub);

		if(addr >= base
			 && addr < (base + cache->actual_size * cache->objects_per_slub)) {
			if(cache->dtor) cache->dtor(cache, obj);

			++slub->slub_priv.freeobjs;
			list_init(sobj);
			list_prepend(&slub->slub_priv.obj_list, sobj);

			if(slub->slub_priv.freeobjs == cache->objects_per_slub) {
				uint64_t pfn = pmem_page_to_pfn(slub);
				uint8_t order = slub_calc_slub_order(cache->actual_size);
				uint8_t zone = buddy_calc_pfn_zone_id(pfn, order);

				list_remove(&slub->slub_priv.node);

				buddy_return_page(slub, order, zone);
				buddy_free(slub);
			}

			spinlock_release(&cache->lock);
			return;
		}
	}

	panic("slub_free: freeing an invaild obj(%p) in cache(%p)", obj, cache);
}

slub_cache_t *slub_create_cache(uint16_t object_size, uint16_t align,
																void (*ctor)(slub_cache_t *, void *),
																void (*dtor)(slub_cache_t *, void *)) {
	if(!object_size || !align || align > MEM_4K
		 || object_size > SLUB_MAX_OBJECT_SIZE)
		return NULL;

	slub_cache_t *new_cache = slub_allocate(&internal_cache);
	if(!new_cache) {
		panic("slub_create_cache: failed to allocate space for new slub cache");
	}

	memset(new_cache, 0, sizeof(slub_cache_t));
	new_cache->align = align;
	new_cache->object_size = object_size;
	new_cache->actual_size =
			math_roundup(math_max(object_size, SLUB_MIN_OBJECT_SIZE), align);
	new_cache->objects_per_slub =
			new_cache->actual_size > SLUB_SMALL_OBJECT_MAXSIZE ?
					slub_calc_large_obj_per_slub(new_cache->actual_size) :
					SLUB_SMALL_OBJECT_AREA_SIZE / new_cache->actual_size;
	new_cache->ctor = ctor;
	new_cache->dtor = dtor;
	list_init(&new_cache->slub_list);

	return new_cache;
}