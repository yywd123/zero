#pragma once

#include <mm/pmem.h>

#include <utils/lock.h>

#define BUDDY_MAX_ORDER (10)
#define BUDDY_SIZE(order) (1 << ((order) + MEM_4KSHIFT))
#define BUDDY_MAX_SIZE BUDDY_SIZE(BUDDY_MAX_ORDER)

#define ZONE_DMA (0)
#define ZONE_DMA32 (1)
#define ZONE_NORMAL (2)
#define ZONE_MAX ZONE_NORMAL

#define ZONE_DMA_LIMIT (0x1000000)
#define ZONE_DMA32_LIMIT (0x100000000)

typedef struct {
	spinlock_t lock;

	list_node_t freelist[BUDDY_MAX_ORDER + 1];

} buddy_zone_t;

int buddy_get_easist_order(uintptr_t base, uint64_t n4kpages_left);
int buddy_get_suitable_order(uint64_t n4kpages);

void buddy_add_region(uintptr_t base, uint64_t n4kpages);
void buddy_zone_init();

page_t *buddy_alloc_zone(uint8_t zone, uint8_t order);
page_t *buddy_alloc(uint8_t zone, uint8_t order);
void buddy_free(page_t *page);

void buddy_dump_zone(int zone);