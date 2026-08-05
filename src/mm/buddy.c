/*
 * buddy allocator -- 以 2^order 个连续物理页为单位分配释放
 *
 * 职责: 管理物理页的分配（aloc/free）、分裂（split）和合并（coalesce）
 *       按 ZONE_DMA / ZONE_DMA32 / ZONE_NORMAL 划分 memory zone,
 *       分配时自动从高 zone 向低 zone fallback
 *
 * 不变量:
 *   - PG_BUDDY flag 表示页块在 freelist 中
 *   - 释放时会尝试与相邻 buddy 合并为更高 order 的块
 *   - buddy_alloc() 失败返回 NULL,由调用者决定是否 panic
 *
 * 详见 doc/learning/memory-layers.md
 */
#include <mm/buddy.h>

#include <utils/list.h>
#include <utils/debug.h>
#include <utils/memutils.h>
#include <utils/atomic.h>

static buddy_zone_t zones[3] = {0};

static uint64_t total_pages = 0;
static uint64_t allocated_pages = 0;

int buddy_get_easiest_order(uintptr_t physical_start,
		uint64_t n4kpages_left) {
	uint64_t pfn = physical_start >> MEM_4KSHIFT;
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

	return -E2BIG;
}

void buddy_add_region(uintptr_t physical_start, uint64_t n4kpages) {
	debug_msg("buddy_add_region: physical_start=0x%016lx n4kpages=%ld\n",
		physical_start, n4kpages);
	if(n4kpages == 0) return;
	if((physical_start & MEM_4KMASK) != 0
			|| n4kpages > UINT64_MAX - (physical_start >> MEM_4KSHIFT)
			|| (physical_start >> MEM_4KSHIFT) + n4kpages
				> g_pages_nr_entries)
		panic("buddy_add_region: invalid physical range start=0x%lx pages=%lu",
			physical_start, n4kpages);

	total_pages += n4kpages;

	uintptr_t current = physical_start;

	while(n4kpages) {
		int order = buddy_get_easiest_order(current, n4kpages);

		if(order < 0) panic("buddy_add_region: order < 0");

		page_t *page = pmem_pfn_to_page(current >> MEM_4KSHIFT);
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
	irq_flags_t irq_flags = 0;

	if(!locked) irq_flags = irq_spinlock_acquire(&z->lock);

	list_node_t *node = list_pop(&z->freelist[order]);

	if(!node) {
		if(!locked) irq_spinlock_release(&z->lock, irq_flags);

		return NULL;
	}

	page_t *page = container_of(node, page_t, buddy_priv.node);

	if(page->flags & (PG_SLUB | PG_BUDDY_ALLOCATED))
		panic("buddy_alloc: free head has active ownership, page=%p flags=%x",
			page, page->flags);

	uint64_t count = 1ull << page->buddy_priv.order;
	for(uint64_t i = 0; i < count; i++)
		page[i].flags &= ~(PG_BUDDY | PG_BUDDY_ALLOCATED);
	page->flags |= PG_BUDDY_ALLOCATED;

	if(!locked) irq_spinlock_release(&z->lock, irq_flags);

	return page;
}

static page_t *__buddy_alloc_slow(uint8_t zone, uint8_t order) {
	buddy_zone_t *z = &zones[zone];

	irq_flags_t irq_flags = irq_spinlock_acquire(&z->lock);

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

		irq_spinlock_release(&z->lock, irq_flags);

		return page;
	}

	irq_spinlock_release(&z->lock, irq_flags);

	return NULL;
}

page_t *buddy_alloc_zone(uint8_t zone, uint8_t order) {
	if(zone > ZONE_MAX || order > BUDDY_MAX_ORDER) return NULL;

	page_t *page = __buddy_alloc_fast(zone, order, false);

	if (!page) page = __buddy_alloc_slow(zone, order);

	if(page) atomic_fetch_add(&allocated_pages, 1ULL << order, ATOMIC_RELAXED);

	return page;
}

/*
 * 从最高 zone 向下 fallback 分配物理页
 * 失败时返回 NULL,由调用者根据上下文决定是否 panic（初始化必需资源）或返回错误
 */
page_t *buddy_alloc(uint8_t zone, uint8_t order) {
	if(zone > ZONE_MAX || order > BUDDY_MAX_ORDER) return NULL;

	for(int i = zone; i >= 0; --i) {
		page_t *page = buddy_alloc_zone(i, order);
		if(page) {
#if 0
			if(i != zone)
				debug_msg("buddy_alloc: order %d fallback from zone %d to zone %d\n",
									order, zone, i);
#endif
			return page;
		}
	}

	return NULL;
}

static void buddy_free_block(page_t *page, uint8_t order, uint8_t zone,
	bool metadata_intact) {
	buddy_zone_t *z = &zones[zone];

	irq_flags_t irq_flags = irq_spinlock_acquire(&z->lock);
	if(!(page->flags & PG_BUDDY_ALLOCATED) || (page->flags & PG_BUDDY))
		panic("buddy_free: duplicate/foreign free page=%p flags=%x",
			page, page->flags);
	if(metadata_intact && (page->buddy_priv.order != order
			|| page->buddy_priv.zone != zone))
		panic("buddy_free: duplicate/corrupt free page=%p flags=%x "
			"order=%u/%d zone=%u/%d", page, page->flags,
			page->buddy_priv.order, order, page->buddy_priv.zone, zone);

	/* This is the free operation's linearization point. */
	page->flags = PG_USED | PG_BUDDY;
	uint64_t pfn = pmem_page_to_pfn(page);

	atomic_sub_fetch(&allocated_pages, 1ULL << order, ATOMIC_RELAXED);

	while(order < BUDDY_MAX_ORDER) {
		page_t *current = pmem_pfn_to_page(pfn);
		uint64_t buddy_pfn = pfn ^ (1ull << order);
		if(buddy_pfn >= g_pages_nr_entries) break;

		page_t *buddy = pmem_pfn_to_page(buddy_pfn);
		if((buddy->flags & (PG_BUDDY | PG_BUDDY_ALLOCATED))
				== (PG_BUDDY | PG_BUDDY_ALLOCATED))
			panic("buddy_free: free buddy retains allocation ownership page=%p",
				buddy);

		if(!(buddy->flags & PG_BUDDY) || buddy->buddy_priv.order != order
			 || buddy->buddy_priv.zone != zone)
			break;

		list_remove(&buddy->buddy_priv.node);

		buddy->flags &= ~PG_BUDDY;
		memset(&buddy->buddy_priv, 0, sizeof(buddy->buddy_priv));

		if(buddy_pfn < pfn) {
			/* 原高地址 head 变成合并块内部页，不得继续伪装成 freelist head。 */
			current->flags &= ~PG_BUDDY;
			memset(&current->buddy_priv, 0, sizeof(current->buddy_priv));
			pfn = buddy_pfn;
		}
		++order;
	}

	page_t *merged_page = pmem_pfn_to_page(pfn);
	merged_page->flags = PG_USED | PG_BUDDY;
	merged_page->buddy_priv.order = order;
	merged_page->buddy_priv.zone = zone;

	list_init(&merged_page->buddy_priv.node);

	list_prepend(&z->freelist[order], &merged_page->buddy_priv.node);

	irq_spinlock_release(&z->lock, irq_flags);
}

void buddy_free(page_t *page) {
	if(!page) return;

	/* order/zone belong to an allocated block and select its single owner lock. */
	int order = page->buddy_priv.order;
	int zone = page->buddy_priv.zone;
	if(order < 0 || order > BUDDY_MAX_ORDER || !ZONE_IS_INDEX_VALID(zone))
		panic("buddy_free: invalid metadata page=%p order=%d zone=%d",
			page, order, zone);
	buddy_free_block(page, order, zone, true);
}

void buddy_free_reclaimed_block(page_t *page, uint8_t order) {
	if(!page) return;
	if(order > BUDDY_MAX_ORDER)
		panic("buddy_free_reclaimed_block: invalid order=%u", order);
	uint64_t pfn = pmem_page_to_pfn(page);
	if(pfn & ((1ULL << order) - 1))
		panic("buddy_free_reclaimed_block: unaligned page=%p pfn=%lu order=%u",
			page, pfn, order);
	uint8_t zone = buddy_calc_pfn_zone_id(pfn, order);
	if(!ZONE_IS_INDEX_VALID(zone))
		panic("buddy_free_reclaimed_block: block crosses zone page=%p order=%u",
			page, order);
	if(page->flags & PG_SLUB)
		panic("buddy_free_reclaimed_block: block still owned by SLUB page=%p",
			page);
	if(!(page->flags & PG_BUDDY_ALLOCATED))
		panic("buddy_free_reclaimed_block: block is not allocated page=%p flags=%x",
			page, page->flags);
	buddy_free_block(page, order, zone, false);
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
	return atomic_load(&allocated_pages, ATOMIC_RELAXED);
}
