#include <kernel/log.h>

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
				math_roundup_const(sizeof(slub_cache_t), 8),
		.objects_per_slub =
				SLUB_SMALL_OBJECT_AREA_SIZE
				/ math_roundup_const(sizeof(slub_cache_t), 8),
		.zone = ZONE_NORMAL,
};

void slub_dump(page_t *slub) {
	printk("slub_dump: slub[%p]=>%p has %d free objects\n", slub,
								(void *)vmem_higher_half_from_page(slub),
								slub->slub_priv.freeobjs);
}

static int slub_calc_slub_order(uint16_t actual_size) {
	if(actual_size <= SLUB_SMALL_OBJECT_MAXSIZE) return 0;

	size_t base_size = actual_size * SLUB_LARGE_OBJECTS_PER_AREA;
	return buddy_get_suitable_order(math_roundup(base_size, MEM_4K) / MEM_4K);
}

static int slub_calc_large_obj_per_slub(uint16_t actual_size) {
	int order = slub_calc_slub_order(actual_size);

	return (MEM_4K << order) / actual_size;
}

static void slub_push_freeobj(page_t *slub, slub_object_t *obj) {
	list_node_t *freelist = slub->slub_priv.freelist;

	list_init(obj);

	if(__unlikely(freelist == NULL)) {
		slub->slub_priv.freelist = obj;
	} else {
		list_prepend(freelist, obj);
	}

	++slub->slub_priv.freeobjs;
}

static void *slub_pop_freeobj(page_t *slub) {
	list_node_t *freelist = slub->slub_priv.freelist;
	slub_object_t *obj = NULL;

	if(freelist) {
		if(freelist->next == freelist) {
			obj = freelist;
			slub->slub_priv.freelist = NULL;
		} else {
			obj = list_pop(freelist);
		}
	}
	if(obj) --slub->slub_priv.freeobjs;

	return obj;
}

static void slub_init_slub_page(slub_cache_t *cache, page_t *slub) {
	int order = slub_calc_slub_order(cache->actual_size);
	int npages = 1 << order;

	for(int i = 0; i < npages; i++) {
		page_t *p = slub + i;
		p->flags |= PG_SLUB;
		p->slub_priv.cache = cache;
		p->slub_priv.slub_page = slub;
	}

	list_init(&slub->slub_priv.node);
	slub->slub_priv.freelist = NULL;
	slub->slub_priv.freeobjs = 0;

	uintptr_t base = vmem_higher_half_from_page(slub);

	for(uint16_t i = 0; i < cache->objects_per_slub; i++) {
		slub_object_t *obj =
				ptr_index(slub_object_t *, base, cache->actual_size, i);

		slub_push_freeobj(slub, obj);
	}
}

static page_t *slub_extend_cache(slub_cache_t *cache) {
	page_t *slub = NULL;

	if(cache->actual_size <= SLUB_SMALL_OBJECT_MAXSIZE) {
		slub = buddy_alloc(cache->zone, 0);
		if(!slub) panic("slub_extend_cache: failed to allocate new slub");
	} else {
		slub = buddy_alloc(cache->zone, slub_calc_slub_order(cache->actual_size));
		if(!slub)
			panic("slub_extend_cache: failed to allocate new slub(largeobj_slub)");
	}

	slub_init_slub_page(cache, slub);
	list_prepend(&cache->slub_list, &slub->slub_priv.node);

	// debug_msg("slub_extend_cache: slub[%p] added to cache[%p]", slub, cache);
	// slub_dump(slub);

	return slub;
}

void slub_init() {
	list_init(&internal_cache.slub_list);
}

void *slub_allocate(slub_cache_t *cache) {
	assert(cache != NULL);
	spinlock_acquire(&cache->lock);

	slub_object_t *obj = NULL;
	page_t *slub = NULL;

	list_for_each_entry(slub, &cache->slub_list, slub_priv.node) {
		obj = slub_pop_freeobj(slub);
		if(obj) goto end;
	}

	slub = slub_extend_cache(cache);
	if(slub) obj = slub_pop_freeobj(slub);

end:
	spinlock_release(&cache->lock);

	if(obj && cache->ctor) cache->ctor(cache, obj);
	return (void *)obj;
}

void slub_free(void *obj) {
	uintptr_t addr = (uintptr_t)obj;
	page_t *page = vmem_higher_half_to_page(addr);
	if(!(page->flags & PG_SLUB))
		panic("slub_free: invalid obj(%p)", obj);

	slub_cache_t *cache = page->slub_priv.cache;

	spinlock_acquire(&cache->lock);

	page_t *slub = page->slub_priv.slub_page;

	if(cache->dtor) cache->dtor(cache, obj);
	slub_push_freeobj(slub, (slub_object_t *)obj);

	if(slub->slub_priv.freeobjs == cache->objects_per_slub) {
		uint64_t pfn = pmem_page_to_pfn(slub);
		uint8_t order = slub_calc_slub_order(cache->actual_size);
		uint8_t zone = buddy_calc_pfn_zone_id(pfn, order);

		list_remove(&slub->slub_priv.node);

		for(int i = 0; i < (1 << order); i++) {
			slub[i].flags = 0;
			memset(&slub[i].slub_priv, 0, sizeof(slub[i].slub_priv));
		}

		buddy_return_page(slub, order, zone);
		buddy_free(slub);
	}

	spinlock_release(&cache->lock);
}

slub_cache_t *slub_create_cache(uint16_t object_size, uint16_t align, uint8_t buddy_zone,
																void (*ctor)(slub_cache_t *, void *),
																void (*dtor)(slub_cache_t *, void *)) {
	if(!object_size || !align || align > MEM_4K
		 || object_size > SLUB_MAX_OBJECT_SIZE || !((align - 1) & 1))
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
	new_cache->zone = buddy_zone;
	list_init(&new_cache->slub_list);

	return new_cache;
}

void slub_dump_cache(slub_cache_t *cache) {
	printk("dumping slub_cache@%016lx\n", (uintptr_t)cache);
	printk("  align=%d obj_size=%d actual_size=%d obj_per_slub=%d\n", cache->align, cache->object_size, cache->actual_size, cache->objects_per_slub);

	page_t *slub = NULL;
	list_for_each_entry(slub, &cache->slub_list, slub_priv.node) {
		printk("    slub@%016lx=> freeobjs=%d\n", (uintptr_t)slub, slub->slub_priv.freeobjs);
	}
}