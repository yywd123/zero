/*
 * SLUB allocator -- 在 buddy 分配的物理页上切割固定大小对象
 *
 * 职责: 为每种对象大小维护专用 cache,从 buddy 获取物理页后切成等大小对象
 *       小对象（≤ SLUB_SMALL_OBJECT_MAXSIZE）使用 order-0 单页,
 *       大对象使用更高 order 的连续页
 *       partial/full 链表分离，分配只访问 partial 首项
 *
 * 回收: 当 slub page 上所有对象都被释放（freeobjs == objects_per_slub）,
 *       将整页归还 buddy allocator内部 cache（存储 slub_cache_t 自身）永不回收
 *
 * 详见 doc/learning/memory-layers.md
 */
#include <kernel/log.h>

#include <mm/slub.h>
#include <mm/buddy.h>
#include <mm/vmem.h>

#include <utils/memutils.h>
#include <utils/math_helper.h>
#include <utils/debug.h>
#include <utils/atomic.h>

#ifdef QEMU_INTEGRATION_TEST
static slub_cache_t *volatile slub_test_failed_extend_cache;

void slub_test_fail_next_extend(slub_cache_t *cache) {
	atomic_store(&slub_test_failed_extend_cache, cache, ATOMIC_RELEASE);
}

static bool slub_test_fail_extend(slub_cache_t *cache) {
	slub_cache_t *expected = cache;
	while(atomic_load(&slub_test_failed_extend_cache, ATOMIC_ACQUIRE) == cache) {
		if(atomic_compare_exchange_weak(&slub_test_failed_extend_cache,
				&expected, NULL, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
			return true;
		expected = cache;
	}
	return false;
}
#endif

static slub_cache_t internal_cache = {
		.align = 8,
		.object_size = sizeof(slub_cache_t),
		.actual_size = math_roundup_const(sizeof(slub_cache_t), 8),
		.base_order = 0,
		.zone = ZONE_NORMAL,
};

void slub_dump(page_t *slub) {
	printk("slub_dump: slub[%p]=>%p has %d free objects\n",
				 slub,
				 (void *)vmem_higher_half_from_page(slub),
				 slub->slub_priv.freeobjs);
}

static size_t slub_max_alignment_padding(uint16_t align) {
	return MEM_4K % align == 0 ? 0 : align - 1;
}

static int slub_calc_slub_order(uint16_t actual_size, uint16_t align) {
	size_t target_objects = actual_size <= SLUB_SMALL_OBJECT_MAXSIZE
		? 1 : SLUB_LARGE_OBJECTS_PER_AREA;
	size_t base_size = slub_max_alignment_padding(align)
		+ (size_t)actual_size * target_objects;

	return buddy_get_suitable_order(math_roundup(base_size, MEM_4K) / MEM_4K);
}

static uintptr_t slub_aligned_area_base(slub_cache_t *cache, page_t *slub) {
	uintptr_t base = vmem_higher_half_from_page(slub);
	/* align 可为非 2 次幂，必须使用取模而不是位掩码。 */
	uintptr_t remainder = base % cache->align;
	return remainder == 0 ? base : base + cache->align - remainder;
}

static uintptr_t slub_object_area_base(page_t *slub) {
	return vmem_higher_half_from_page(slub) + slub->slub_priv.object_offset;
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

static bool slub_object_is_free(page_t *slub, const slub_object_t *obj) {
	list_node_t *head = slub->slub_priv.freelist;
	if(!head) return false;

	list_node_t *node = head;
	for(uint16_t visited = 0;
			visited < slub->slub_priv.objects; visited++) {
		if(node == (const list_node_t *)obj) return true;
		node = node->next;
		if(node == head) return false;
	}
	panic("slub_free: corrupted freelist for slab=%p", slub);
}

static void slub_init_slub_page(slub_cache_t *cache, page_t *slub,
		uint8_t order) {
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
	slub->slub_priv.order = order;

	uintptr_t raw_base = vmem_higher_half_from_page(slub);
	uintptr_t base = slub_aligned_area_base(cache, slub);
	size_t object_offset = base - raw_base;
	size_t area_size = MEM_4K << order;
	size_t objects = (area_size - object_offset) / cache->actual_size;
	if(object_offset > UINT16_MAX || objects == 0 || objects > UINT16_MAX)
		panic("slub: invalid layout size=%u align=%u order=%u offset=%lu objects=%lu",
			cache->actual_size, cache->align, order, object_offset, objects);
	slub->slub_priv.object_offset = object_offset;
	slub->slub_priv.objects = objects;

	for(uint16_t i = 0; i < slub->slub_priv.objects; i++) {
		slub_object_t *obj =
				ptr_index(slub_object_t *, base, cache->actual_size, i);

		slub_push_freeobj(slub, obj);
	}
}

static page_t *slub_extend_cache(slub_cache_t *cache) {
#ifdef QEMU_INTEGRATION_TEST
	if(slub_test_fail_extend(cache)) return NULL;
#endif
	uint8_t order = cache->base_order;
	page_t *slub = buddy_alloc(cache->zone, order);
	if(!slub) return NULL;

	slub_init_slub_page(cache, slub, order);
	list_prepend(&cache->partial_slabs, &slub->slub_priv.node);

	return slub;
}

void slub_init() {
	list_init(&internal_cache.partial_slabs);
	list_init(&internal_cache.full_slabs);
}

void *slub_allocate(slub_cache_t *cache) {
	assert(cache != NULL);
	irq_flags_t irq_flags = irq_spinlock_acquire(&cache->lock);

	page_t *slub = list_empty(&cache->partial_slabs) ? NULL
		: container_of(cache->partial_slabs.next, page_t, slub_priv.node);
	if(!slub) slub = slub_extend_cache(cache);

	slub_object_t *obj = slub ? slub_pop_freeobj(slub) : NULL;
	if(obj && slub->slub_priv.freeobjs == 0) {
		list_remove(&slub->slub_priv.node);
		list_prepend(&cache->full_slabs, &slub->slub_priv.node);
	}

	irq_spinlock_release(&cache->lock, irq_flags);

	if(obj && cache->ctor) cache->ctor(cache, obj);
	return (void *)obj;
}

void slub_free(void *obj) {
	if(!obj) panic("slub_free: NULL object");
	uintptr_t addr = (uintptr_t)obj;
	if((addr & g_machine_conf.vmem_higher_half_mask)
			!= g_machine_conf.vmem_higher_half_mask)
		panic("slub_free: object is outside the higher-half direct map: %p", obj);
	uint64_t pfn = vmem_higher_half_pfn(addr);
	if(pfn >= g_pages_nr_entries)
		panic("slub_free: object PFN out of range: obj=%p pfn=%lu", obj, pfn);
	page_t *page = &g_pages[pfn];
	if(!(page->flags & PG_SLUB)) panic("slub_free: invalid obj(%p)", obj);

	slub_cache_t *cache = page->slub_priv.cache;

	assert(!list_empty(&internal_cache.partial_slabs)
		|| !list_empty(&internal_cache.full_slabs));

	if(page->flags & PG_BUDDY)
		panic("slub_free: PG_SLUB|PG_BUDDY both set, obj=%p page=%p flags=%x",
					obj,
					page,
					page->flags);

	if(!cache || (uintptr_t)cache < g_machine_conf.vmem_higher_half_mask)
		panic("slub_free: corrupted cache %p for obj=%p page=%p flags=%x",
					cache,
					obj,
					page,
					page->flags);

	irq_flags_t irq_flags = irq_spinlock_acquire(&cache->lock);

	page_t *slub = page->slub_priv.slub_page;
	uintptr_t slub_addr = (uintptr_t)slub;
	uintptr_t pages_begin = (uintptr_t)g_pages;
	uintptr_t pages_end = pages_begin + g_pages_nr_entries * sizeof(*g_pages);
	if(!slub || slub_addr < pages_begin || slub_addr >= pages_end
			|| (slub_addr - pages_begin) % sizeof(*g_pages) != 0
			|| !(slub->flags & PG_SLUB) || slub->slub_priv.cache != cache)
		panic("slub_free: corrupted slab owner for obj=%p page=%p slab=%p",
			obj, page, slub);
	uintptr_t slab_base = slub_object_area_base(slub);
	if(addr < slab_base)
		panic("slub_free: object %p precedes slab=%p", obj, slub);
	uintptr_t offset = addr - slab_base;
	size_t object_area =
		(size_t)cache->actual_size * slub->slub_priv.objects;
	if(offset >= object_area || offset % cache->actual_size != 0)
		panic("slub_free: misaligned or foreign object %p for slab=%p size=%u",
			obj, slub, cache->actual_size);
	if(slub->slub_priv.freeobjs > slub->slub_priv.objects)
		panic("slub_free: invalid free count %u/%u for slab=%p",
			slub->slub_priv.freeobjs, slub->slub_priv.objects, slub);
	if(slub_object_is_free(slub, obj))
		panic("slub_free: double free obj=%p slab=%p", obj, slub);

	/*
	 * The allocated object pins this slab against reclamation. Drop the cache
	 * lock before invoking an external destructor, then revalidate the object
	 * before publishing it to the freelist.
	 */
	irq_spinlock_release(&cache->lock, irq_flags);
	if(cache->dtor) cache->dtor(cache, obj);
	irq_flags = irq_spinlock_acquire(&cache->lock);
	if(!(slub->flags & PG_SLUB) || slub->slub_priv.cache != cache
			|| slub_object_is_free(slub, obj))
		panic("slub_free: object changed while destructor ran obj=%p slab=%p",
			obj, slub);

	bool was_full = slub->slub_priv.freeobjs == 0;
	if(was_full) {
		list_remove(&slub->slub_priv.node);
		list_prepend(&cache->partial_slabs, &slub->slub_priv.node);
	}

	slub_push_freeobj(slub, (slub_object_t *)obj);

	if(slub->slub_priv.freeobjs == slub->slub_priv.objects) {
		assert(cache != &internal_cache);

		uint8_t order = slub->slub_priv.order;

		list_remove(&slub->slub_priv.node);

		for(int i = 0; i < (1 << order); i++) {
			slub[i].flags &= ~PG_SLUB;
			memset(&slub[i].slub_priv, 0, sizeof(slub[i].slub_priv));
		}

		buddy_free_reclaimed_block(slub, order);
	}

	irq_spinlock_release(&cache->lock, irq_flags);
}

slub_cache_t *slub_create_cache(uint16_t object_size,
																uint16_t align,
																uint8_t buddy_zone,
																void (*ctor)(slub_cache_t *, void *),
																void (*dtor)(slub_cache_t *, void *)) {
	if(!object_size || !align || align > MEM_4K
		 || object_size > SLUB_MAX_OBJECT_SIZE || buddy_zone > ZONE_MAX)
		return NULL;
	size_t actual_size = math_roundup(
		(size_t)math_max(object_size, SLUB_MIN_OBJECT_SIZE), (size_t)align);
	if(actual_size > UINT16_MAX) return NULL;

	slub_cache_t *new_cache = slub_allocate(&internal_cache);
	if(!new_cache) return NULL;

	memset(new_cache, 0, sizeof(slub_cache_t));
	new_cache->align = align;
	new_cache->object_size = object_size;
	new_cache->actual_size = actual_size;
	int base_order = slub_calc_slub_order(new_cache->actual_size, align);
	if(base_order < 0) {
		slub_free(new_cache);
		return NULL;
	}
	new_cache->base_order = base_order;
	new_cache->ctor = ctor;
	new_cache->dtor = dtor;
	new_cache->zone = buddy_zone;
	list_init(&new_cache->partial_slabs);
	list_init(&new_cache->full_slabs);

	return new_cache;
}

void slub_dump_cache(slub_cache_t *cache) {
	printk("dumping slub_cache@%016lx\n", (uintptr_t)cache);
	printk("  align=%d obj_size=%d actual_size=%d base_order=%d\n",
				 cache->align,
				 cache->object_size,
				 cache->actual_size,
				 cache->base_order);

	page_t *slub = NULL;
	list_for_each_entry(slub, &cache->partial_slabs, slub_priv.node) {
		printk("    partial slub@%016lx order=%u free=%u/%u\n",
					 (uintptr_t)slub,
					 slub->slub_priv.order,
					 slub->slub_priv.freeobjs,
					 slub->slub_priv.objects);
	}
	list_for_each_entry(slub, &cache->full_slabs, slub_priv.node) {
		printk("    full slub@%016lx order=%u objects=%u\n",
					 (uintptr_t)slub,
					 slub->slub_priv.order,
					 slub->slub_priv.objects);
	}
}
