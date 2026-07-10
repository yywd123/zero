#pragma once

#include <mm/pmem.h>

#include <utils/lock.h>

#define BUDDY_MAX_ORDER (10)
#define BUDDY_SIZE(order) (1 << ((order) + MEM_4KSHIFT))
#define BUDDY_MAX_SIZE BUDDY_SIZE(BUDDY_MAX_ORDER)

#define ZONE_DMA (0)
#define ZONE_DMA32 (1)
#define ZONE_NORMAL (2)
#define ZONE_INVALID (0xff)
#define ZONE_MAX ZONE_NORMAL
static_assert(ZONE_MAX < ZONE_INVALID, "too many buddy zones");

#define ZONE_IS_INDEX_VALID(z) ((z) <= ZONE_MAX)

#define ZONE_DMA_LIMIT (0x1000000)
#define ZONE_DMA32_LIMIT (0x100000000)

typedef struct {
	spinlock_t lock;

	list_node_t freelist[BUDDY_MAX_ORDER + 1];

} buddy_zone_t;

int buddy_get_easiest_order(uintptr_t base, uint64_t n4kpages_left);
int buddy_get_suitable_order(uint64_t n4kpages);

void buddy_add_region(uintptr_t base, uint64_t n4kpages);
void buddy_init();
void buddy_zone_init();

page_t *buddy_alloc_zone(uint8_t zone, uint8_t order);
page_t *buddy_alloc(uint8_t zone, uint8_t order);
void buddy_free(page_t *page);
/*
	将一个在其他地方buddy元数据被覆盖的区域手动归还
	该函数仅填充基本元数据 请后续立刻调用buddy_free以释放该区域
*/
void buddy_return_page(page_t *page, uint8_t order, uint8_t zone);

uint8_t buddy_calc_pfn_zone_id(uint64_t pfn, uint8_t order);

void buddy_dump_zone(int zone);

uint64_t buddy_total_pages(void);
uint64_t buddy_allocated_pages(void);