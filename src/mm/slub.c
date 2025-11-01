#include <mm/slub.h>
#include <mm/buddy.h>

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

static int __slub_calc_slub_order(uint16_t actual_size) {
	if(actual_size <= SLUB_SMALL_OBJECT_MAXSIZE) return 0;

	size_t base_size = actual_size * SLUB_LARGE_OBJECTS_PER_AREA;
	return buddy_get_suitable_order(math_roundup(base_size, MEM_4K));
}

static int __slub_calc_large_obj_per_slub(uint16_t actual_size) {
	int order = __slub_calc_slub_order(actual_size);

	return (MEM_4K << order) / actual_size;
}

static void __slub_init(slub_cache_t *cache, page_t *page) {
	page->flags |= PG_SLUB;
	page->slub_priv.freeobjs = cache->objects_per_slub;
	page->slub_priv.node.next = NULL;

	list_node_t *list = &page->slub_priv.obj_list;
	uintptr_t base = pmem_page_to_pfn(page) << MEM_4KSHIFT;

	list->next = NULL;
	for(uint16_t i = 0; i < cache->objects_per_slub; i++) {
		slub_object_t *obj = (slub_object_t *)(base + i * cache->actual_size);
		if(cache->ctor) cache->ctor(cache, &obj->obj);

		list_prepend(list, &obj->node);
	}
}

static page_t *__slub_extend_cache(slub_cache_t *cache) {
	page_t *p = NULL;

	if(cache->actual_size <= SLUB_SMALL_OBJECT_MAXSIZE) {
		p = buddy_alloc(ZONE_NORMAL, 0);
		if(!p) panic("__slub_extend_cache: failed to allocate new page");
	} else {
		p = buddy_alloc(ZONE_NORMAL, __slub_calc_slub_order(cache->actual_size));
		if(!p)
			panic("__slub_extend_cache: failed to allocate new page(largeobj_slub)");
	}

	__slub_init(cache, p);
	list_prepend(&cache->slub_list, &p->slub_priv.node);

	return p;
}

void *slub_allocate(slub_cache_t *cache) {
	assert(cache != NULL);
	spinlock_acquire(&cache->lock);

	slub_object_t *obj = NULL;

	list_node_t *slub = &cache->slub_list;
	while((slub = list_next_node(slub)) != NULL) {
		page_t *page = container_of(slub, page_t, slub_priv.node);

		obj = (slub_object_t *)list_next_node(&page->slub_priv.obj_list);
		if(obj) {
			--page->slub_priv.freeobjs;
			list_remove(&page->slub_priv.obj_list, &obj->node);
			spinlock_release(&cache->lock);

			return (void *)&obj->obj;
		}
	}

	page_t *new_page = __slub_extend_cache(cache);
	if(new_page) {
		obj = (slub_object_t *)list_next_node(&new_page->slub_priv.obj_list);
		--new_page->slub_priv.freeobjs;
		list_remove(&new_page->slub_priv.obj_list, &obj->node);
		spinlock_release(&cache->lock);

		return (void *)&obj->obj;
	}

	spinlock_release(&cache->lock);

	return NULL;
}

void slub_free(slub_cache_t *cache, void *obj) {
	slub_object_t *sobj = container_of(obj, slub_object_t, obj);
	uintptr_t addr = (uintptr_t)sobj;

	spinlock_acquire(&cache->lock);

	list_node_t *slub = &cache->slub_list;
	while((slub = list_next_node(slub)) != NULL) {
		page_t *page = container_of(slub, page_t, slub_priv.node);
		uintptr_t base = pmem_page_to_pfn(page) << MEM_4KSHIFT;

		if(addr >= base
			 && addr < (base + cache->actual_size * cache->objects_per_slub)) {
			if(cache->dtor) cache->dtor(cache, obj);
			++page->slub_priv.freeobjs;
			list_prepend(&page->slub_priv.obj_list, &sobj->node);

			if(page->slub_priv.freeobjs == cache->objects_per_slub) {
				list_remove(&cache->slub_list, slub);
				page->flags &= ~PG_SLUB;
				page->buddy_priv.order = __slub_calc_slub_order(cache->actual_size);
				page->buddy_priv.node.next = NULL;

				uint64_t pfn = pmem_page_to_pfn(page);

				if(pfn < (ZONE_DMA_LIMIT >> MEM_4KSHIFT))
					page->buddy_priv.zone = ZONE_DMA;
				else if(pfn < (ZONE_DMA32_LIMIT >> MEM_4KSHIFT))
					page->buddy_priv.zone = ZONE_DMA32;
				else
					page->buddy_priv.zone = ZONE_NORMAL;

				buddy_free(page);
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
			math_roundup(object_size + sizeof(slub_object_t), align);
	new_cache->objects_per_slub =
			new_cache->actual_size > SLUB_SMALL_OBJECT_MAXSIZE ?
					__slub_calc_large_obj_per_slub(new_cache->actual_size) :
					SLUB_SMALL_OBJECT_AREA_SIZE / new_cache->actual_size;
	new_cache->ctor = ctor;
	new_cache->dtor = dtor;

	return new_cache;
}