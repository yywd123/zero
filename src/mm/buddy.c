#include <mm/buddy.h>
#include <mm/vmem.h>

#include <utils/list.h>
#include <utils/debug.h>

static buddy_zone_t zones[3] = {0};

int buddy_get_easist_order(uintptr_t base, uint64_t n4kpages_left) {
	uint64_t pfn = base >> MEM_4KSHIFT;

	for(int order = 0; order <= BUDDY_MAX_ORDER; ++order) {
		if(n4kpages_left < (1ull << order)) return order - 1;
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
	serial_printf("buddy_add_region: base: 0x%016lx, n4kpages: %ld\n", vaddr,
								n4kpages);
	assert((vaddr & MEM_4KMASK) == 0);

	if(!n4kpages) return;

	uintptr_t current = vaddr;

	while(n4kpages) {
		int order = buddy_get_easist_order(current, n4kpages);

		if(order < 0) panic("buddy_add_region: order < 0");

		// serial_printf("buddy_add_region: appending 0x%016x to freelist[%d]\n",
		// 							current, order);

		page_t *page = vmem_higher_half_to_page(current);
		page->buddy_priv.order = order;
		page->buddy_priv.zone = ZONE_NORMAL;
		page->flags = PG_USED | PG_BUDDY;

		always_assert(!page->buddy_priv.node.next && "next not null");

		list_prepend(&zones[ZONE_NORMAL].freelist[order], &page->buddy_priv.node);

		current += (MEM_4K << order);
		n4kpages -= (1ull << order);
	}
}

void buddy_zone_init() {
	for(int i = 0; i <= BUDDY_MAX_ORDER; ++i) {
		// serial_printf("buddy_zone_init: scanning order %d\n", i);

		list_node_t *node = list_next_node(&zones[ZONE_NORMAL].freelist[i]);
		while(node) {
			page_t *page = container_of(node, page_t, buddy_priv.node);
			size_t pfn = pmem_page_to_pfn(page);

			// serial_printf("buddy_zone_init: addr=0x%016x\n", pfn << MEM_4KSHIFT);

			list_node_t *next = list_next_node(node);

			if(pfn < (ZONE_DMA_LIMIT >> MEM_4KSHIFT)) {
				// serial_printf("buddy_zone_init: addr=0x%016x is in zone DMA\n",
				// 							pfn << MEM_4KSHIFT);
				list_remove(&zones[ZONE_NORMAL].freelist[i], node);
				list_prepend(&zones[ZONE_DMA].freelist[i], node);

				page->buddy_priv.zone = ZONE_DMA;
			} else if(pfn < (ZONE_DMA32_LIMIT >> MEM_4KSHIFT)) {
				// serial_printf("buddy_zone_init: addr=0x%016x is in zone DMA32\n",
				// 							pfn << MEM_4KSHIFT);
				list_remove(&zones[ZONE_NORMAL].freelist[i], node);
				list_prepend(&zones[ZONE_DMA32].freelist[i], node);

				page->buddy_priv.zone = ZONE_DMA32;
			}

			node = next;
		}
	}
}

static page_t *__buddy_alloc_fast(uint8_t zone, uint8_t order, bool locked) {
	buddy_zone_t *z = &zones[zone];

	if(!locked) spinlock_acquire(&z->lock);

	list_node_t *head = &z->freelist[order];
	list_node_t *node = list_next_node(head);

	if(!node) {
		if(!locked) spinlock_release(&z->lock);

		return NULL;
	}

	page_t *page = container_of(node, page_t, buddy_priv.node);
	page->flags &= ~PG_BUDDY;

	list_remove(head, node);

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

		for(int j = i - 1; j >= order; --j) {
			page_t *buddy = pmem_pfn_to_page(pfn | (1 << j));

			buddy->buddy_priv.order = j;
			buddy->buddy_priv.zone = zone;
			buddy->flags = PG_USED | PG_BUDDY;

			// 检查未被初始化的buddy的next指针是否被污染
			always_assert(!buddy->buddy_priv.node.next);

			list_prepend(&z->freelist[j], &buddy->buddy_priv.node);

			if(j == order) {
				page->flags &= ~PG_BUDDY;
				page->buddy_priv.order = j;

				spinlock_release(&z->lock);

				return page;
			}
		}
	}

	serial_printf("buddy_alloc_slow: failed to allocate order %d in zone %d\n",
								order, zone);

	spinlock_release(&z->lock);

	return NULL;
}

page_t *buddy_alloc_zone(uint8_t zone, uint8_t order) {
	if(zone > ZONE_MAX || order > BUDDY_MAX_ORDER) return NULL;

	page_t *page = __buddy_alloc_fast(zone, order, false);

	return page ? page : __buddy_alloc_slow(zone, order);
}

page_t *buddy_alloc(uint8_t zone, uint8_t order) {
	if(zone > ZONE_MAX || order > BUDDY_MAX_ORDER) return NULL;

	for(int i = zone; i >= 0; --i) {
		page_t *page = buddy_alloc_zone(i, order);
		if(page) return page;
	}

	panic("buddy_alloc: failed");
}

void buddy_free(page_t *page) {
	if(!page) return;

	if(page->flags & PG_BUDDY) {
		panic("buddy_free: trying to free an unallocated buddy(%p)\n", page);
		return;
	}

	page->flags = PG_USED | PG_BUDDY;

	int order = page->buddy_priv.order;
	int zone = page->buddy_priv.zone;
	uint64_t pfn = pmem_page_to_pfn(page);
	buddy_zone_t *z = &zones[zone];

	spinlock_acquire(&z->lock);

	while(order < BUDDY_MAX_ORDER) {
		uint64_t buddy_pfn = pfn ^ (1 << order);
		page_t *buddy = pmem_pfn_to_page(buddy_pfn);

		if(!(buddy->flags & PG_BUDDY) || buddy->buddy_priv.order != order
			 || buddy->buddy_priv.zone != zone)
			break;

		list_remove(&z->freelist[order], &buddy->buddy_priv.node);

		buddy->flags &= ~PG_BUDDY;

		if(buddy_pfn < pfn) pfn = buddy_pfn;
		++order;
	}

	serial_printf("buddy_free: merged_block: order=%d, zone=%d, pfn=0x%lx\n",
								order, zone, pfn);

	page_t *merged_page = pmem_pfn_to_page(pfn);
	merged_page->buddy_priv.order = order;
	merged_page->buddy_priv.zone = zone;
	merged_page->flags = PG_USED | PG_BUDDY;

	list_prepend(&z->freelist[order], &merged_page->buddy_priv.node);

	spinlock_release(&z->lock);
}

void buddy_dump_zone(int zone) {
	int total_page = 0;

	serial_printf("dumping buddy zones[%d]:\n", zone);

	for(int order = 0; order <= BUDDY_MAX_ORDER; ++order) {
		int count = 0;
		list_node_t *node = list_next_node(&zones[zone].freelist[order]);

		serial_printf("order %d:\n", order);

		while(node) {
			page_t *page = container_of(node, page_t, buddy_priv.node);
			serial_printf("\t#0x%016lx\n", pmem_page_to_pfn(page) << MEM_4KSHIFT);
			node = node->next;
			count++;
		}

		serial_printf("\tcount: %d(%d KB)\n", count, count * 4 * (1 << order));

		total_page += count * (1 << order);
	}

	serial_printf("total available pages: %d\n", total_page);
}