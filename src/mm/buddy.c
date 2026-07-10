#include <mm/buddy.h>
#include <mm/vmem.h>

#include <utils/list.h>
#include <utils/debug.h>
#include <utils/memutils.h>

static buddy_zone_t zones[3] = {0};

static uint64_t total_pages = 0;
static uint64_t allocated_pages = 0;

int buddy_get_easiest_order(uintptr_t vaddr, uint64_t n4kpages_left) {
	//	因为传进来的vaddr都是paddr的恒等映射 所以这里直接去掉mask得到paddr
	uintptr_t paddr = vmem_strip_mask(vaddr);
	uint64_t pfn = paddr >> MEM_4KSHIFT;
	uint64_t pfn_back = pfn;

	uintptr_t next_limit_pfn = ~0;
	uint8_t zone = buddy_calc_pfn_zone_id(pfn, 0);
	if(zone == ZONE_DMA32) next_limit_pfn = ZONE_DMA32_LIMIT >> MEM_4KSHIFT;
	if(zone == ZONE_DMA) next_limit_pfn = ZONE_DMA_LIMIT >> MEM_4KSHIFT;

	for(int order = 0; order <= BUDDY_MAX_ORDER; ++order) {
		uint64_t page_count = 1ull << order;

		if(pfn_back + page_count > next_limit_pfn) return order - 1;

		if(n4kpages_left < page_count) return order - 1;
		if(pfn & 1) return order;

		pfn >>= 1;
	}

	return BUDDY_MAX_ORDER;
}

int buddy_get_suitable_order(uint64_t n4kpages) {
	for(int order = 0; order <= BUDDY_MAX_ORDER; ++order) {
		if(n4kpages <= (1ull << order)) return order;
	}

	return BUDDY_MAX_ORDER;
}

void buddy_add_region(uintptr_t vaddr, uint64_t n4kpages) {
	debug_msg("buddy_add_region: vaddr: 0x%016lx, n4kpages: %ld", vaddr,
						n4kpages);
	assert((vaddr & MEM_4KMASK) == 0);

	if(n4kpages == 0) return;

	total_pages += n4kpages;

	uintptr_t current = vaddr;

	while(n4kpages) {
		int order = buddy_get_easiest_order(current, n4kpages);

		if(order < 0) panic("buddy_add_region: order < 0");

		page_t *page = vmem_higher_half_to_page(current);
		page->flags = PG_USED | PG_BUDDY;
		page->buddy_priv.order = order;
		page->buddy_priv.zone = ZONE_NORMAL;

		list_init(&page->buddy_priv.node);
		list_prepend(&zones[ZONE_NORMAL].freelist[order], &page->buddy_priv.node);

		current += (MEM_4K << order);
		n4kpages -= (1ull << order);
	}
}

void buddy_init() {
	for(int z = 0; z <= ZONE_MAX; ++z)
		for(int i = 0; i <= BUDDY_MAX_ORDER; ++i) list_init(&zones[z].freelist[i]);
}

void buddy_zone_init() {
	for(int order = 0; order <= BUDDY_MAX_ORDER; ++order) {
		page_t *page = NULL;
		list_for_each_entry(page, &zones[ZONE_NORMAL].freelist[order],
												buddy_priv.node) {
			size_t pfn = pmem_page_to_pfn(page);
			uint8_t zone = buddy_calc_pfn_zone_id(pfn, order);

			if(zone != ZONE_NORMAL) {
				list_remove(&page->buddy_priv.node);
				list_prepend(&zones[zone].freelist[order], &page->buddy_priv.node);

				page->buddy_priv.zone = zone;
			}
		}
	}
}

static page_t *__buddy_alloc_fast(uint8_t zone, uint8_t order, bool locked) {
	buddy_zone_t *z = &zones[zone];

	if(!locked) spinlock_acquire(&z->lock);

	list_node_t *node = list_pop(&z->freelist[order]);

	if(!node) {
		if(!locked) spinlock_release(&z->lock);

		return NULL;
	}

	page_t *page = container_of(node, page_t, buddy_priv.node);
	page->flags &= ~PG_BUDDY;

	if(!locked) spinlock_release(&z->lock);

	return page;
}

static page_t *__buddy_alloc_slow(uint8_t zone, uint8_t order) {
	buddy_zone_t *z = &zones[zone];

	spinlock_acquire(&z->lock);

	for(int i = order + 1; i <= BUDDY_MAX_ORDER; ++i) {
		page_t *page = __buddy_alloc_fast(zone, i, true);

		if(!page) continue;

		uint64_t pfn = pmem_page_to_pfn(page);

		// 从高order往低order 从高地址到低地址分裂 每次把高半部分放回freelist
		for(int j = i - 1; j >= order; --j) {
			page_t *buddy = pmem_pfn_to_page(pfn | (1ull << j));

			buddy->buddy_priv.order = j;
			buddy->buddy_priv.zone = zone;
			buddy->flags = PG_USED | PG_BUDDY;

			list_prepend(&z->freelist[j], &buddy->buddy_priv.node);
		}

		page->flags &= ~PG_BUDDY;
		page->buddy_priv.order = order;

		spinlock_release(&z->lock);

		return page;
	}

	// fallback handled by caller (buddy_alloc)

	spinlock_release(&z->lock);

	return NULL;
}

page_t *buddy_alloc_zone(uint8_t zone, uint8_t order) {
	if(zone > ZONE_MAX || order > BUDDY_MAX_ORDER) return NULL;

	page_t *page = __buddy_alloc_fast(zone, order, false);

	if (!page) page = __buddy_alloc_slow(zone, order);

	if (page) allocated_pages += (1 << order);

	return page;
}

page_t *buddy_alloc(uint8_t zone, uint8_t order) {
	if(zone > ZONE_MAX || order > BUDDY_MAX_ORDER) return NULL;

	for(int i = zone; i >= 0; --i) {
		page_t *page = buddy_alloc_zone(i, order);
		if(page) {
#if 0
			if(i != zone)
				debug_msg("buddy_alloc: order %d fallback from zone %d to zone %d",
									order, zone, i);
#endif
			return page;
		}
	}

	panic("buddy_alloc: failed");
}

void buddy_return_page(page_t *page, uint8_t order, uint8_t zone) {
	page->flags = PG_USED;
	page->buddy_priv.order = order;
	page->buddy_priv.zone = zone;

	list_init(&page->buddy_priv.node);
}

void buddy_free(page_t *page) {
	if(!page) return;

	if(page->flags & PG_BUDDY) {
		panic("buddy_free: trying to free an unallocated buddy(%p)", page);
		return;
	}

	page->flags = PG_USED | PG_BUDDY;

	int order = page->buddy_priv.order;
	int zone = page->buddy_priv.zone;
	uint64_t pfn = pmem_page_to_pfn(page);
	buddy_zone_t *z = &zones[zone];

	spinlock_acquire(&z->lock);

	allocated_pages -= (1 << order);

	while(order < BUDDY_MAX_ORDER) {
		uint64_t buddy_pfn = pfn ^ (1ull << order);
		if(buddy_pfn >= g_pages_nr_entries) break;

		page_t *buddy = pmem_pfn_to_page(buddy_pfn);

		if(!(buddy->flags & PG_BUDDY) || buddy->buddy_priv.order != order
			 || buddy->buddy_priv.zone != zone)
			break;

		list_remove(&buddy->buddy_priv.node);

		buddy->flags &= ~PG_BUDDY;
		memset(&buddy->buddy_priv, 0, sizeof(buddy->buddy_priv));

		if(buddy_pfn < pfn) pfn = buddy_pfn;
		++order;
	}

	// debug_msg("buddy_free: merged_block: order=%d, zone=%d, pfn=0x%lx",
	// 							order, zone, pfn);

	page_t *merged_page = pmem_pfn_to_page(pfn);
	merged_page->flags = PG_USED | PG_BUDDY;
	merged_page->buddy_priv.order = order;
	merged_page->buddy_priv.zone = zone;

	list_init(&merged_page->buddy_priv.node);

	list_prepend(&z->freelist[order], &merged_page->buddy_priv.node);

	spinlock_release(&z->lock);
}

uint8_t buddy_calc_pfn_zone_id(uint64_t pfn, uint8_t order) {
	uint64_t page_count = 1ull << order;

	const uint64_t dma_limit_pfn = ZONE_DMA_LIMIT >> MEM_4KSHIFT;
	const uint64_t dma32_limit_pfn = ZONE_DMA32_LIMIT >> MEM_4KSHIFT;

	if(pfn < dma_limit_pfn) {
		if(pfn + page_count <= dma_limit_pfn) return ZONE_DMA;

		//	跨zone了
		return ZONE_INVALID;
	}

	if(pfn < dma32_limit_pfn) {
		if(pfn + page_count <= dma32_limit_pfn) return ZONE_DMA32;

		//	跨zone了
		return ZONE_INVALID;
	}

	return ZONE_NORMAL;
}

void buddy_dump_zone(int zone) {
	size_t total_page = 0;

	printk("dumping buddy zones[%d]:\n", zone);

	for(int order = 0; order <= BUDDY_MAX_ORDER; ++order) {
		int count = 0;
		page_t *page = NULL;

		printk("order %d:\n", order);

		list_for_each_entry(page, &zones[zone].freelist[order], buddy_priv.node) {
			printk("\t#0x%016lx\n", pmem_page_to_pfn(page) << MEM_4KSHIFT);
			count++;
		}

		printk("\tcount: %d(%lld KB)\n", count, count * 4 * (1ull << order));

		total_page += count * (1 << order);
	}

	printk("total available pages: %ld\n", total_page);
}

uint64_t buddy_total_pages(void) {
	return total_pages;
}

uint64_t buddy_allocated_pages(void) {
	return allocated_pages;
}