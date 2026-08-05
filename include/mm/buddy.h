/*
 * Buddy Allocator -- 以 2^order 个连续物理页为单位分配/释放
 *
 * 三个 memory zone（按物理地址范围划分):
 *   ZONE_DMA    0 ~ 16 MiB        旧 ISA DMA 设备
 *   ZONE_DMA32  16 MiB ~ 4 GiB    32-bit 总线 DMA 设备
 *   ZONE_NORMAL 4 GiB 以上        普通分配
 *
 * buddy_alloc 失败返回 NULL（不 panic）,由调用者根据上下文决定处理方式
 * 初始化必需资源（如 per-CPU 区域、IDT、AP stack）的调用者应 panic 并说明原因
 *
 * 详见 doc/learning/memory-layers.md
 */
#pragma once

#include <mm/pmem.h>

#include <utils/lock.h>

#define BUDDY_MAX_ORDER (10)                                                    /* 最大 order: 1024 页 = 4 MiB */
#define BUDDY_SIZE(order) (1 << ((order) + MEM_4KSHIFT))
#define BUDDY_MAX_SIZE BUDDY_SIZE(BUDDY_MAX_ORDER)

#define ZONE_DMA (0)             /* 0 ~ 16 MiB */
#define ZONE_DMA32 (1)           /* 16 MiB ~ 4 GiB */
#define ZONE_NORMAL (2)          /* 4 GiB 以上 */
#define ZONE_INVALID (0xff)
#define ZONE_MAX ZONE_NORMAL
static_assert(ZONE_MAX < ZONE_INVALID, "too many buddy zones");

#define ZONE_IS_INDEX_VALID(z) ((z) <= ZONE_MAX)

#define ZONE_DMA_LIMIT (0x1000000)       /* 16 MiB */
#define ZONE_DMA32_LIMIT (0x100000000)   /* 4 GiB */

typedef struct {
	irq_spinlock_t lock;
	list_node_t freelist[BUDDY_MAX_ORDER + 1];  /* 每个 order 一个空闲链表 */
} buddy_zone_t;

/* 计算一个连续区域中最容易合并的最高 order */
int buddy_get_easiest_order(uintptr_t physical_start,
	uint64_t n4kpages_left);
/* 找到能容纳 n4kpages 的最小 order；超出最大 block 时返回 -E2BIG。 */
int buddy_get_suitable_order(uint64_t n4kpages);

/* 将连续物理区域加入freelist；参数是物理地址，不是direct-map alias。 */
void buddy_add_region(uintptr_t physical_start, uint64_t n4kpages);
void buddy_init(void);
/* 将 ZONE_NORMAL 中跨 zone 的 block 重新分配到正确 zone */
void buddy_zone_init(void);

/* 从指定 zone 分配（不 fallback 到更低 zone）失败返回 NULL */
page_t *buddy_alloc_zone(uint8_t zone, uint8_t order);
/*
 * 从指定 zone 向下 fallback 分配失败返回 NULL
 * 调用者应:
 *   - 初始化必需资源时: panic 并说明无法继续的原因
 *   - 可选/可重试分配时: 返回错误
 */
page_t *buddy_alloc(uint8_t zone, uint8_t order);
/*
 * 释放 page 并尝试向上合并相邻 buddy block。
 * 仅分配 block head 持有 PG_BUDDY_ALLOCATED；free 在 zone lock 内消费该标志，
 * 因而合并后遗留的旧 head 不能再次作为 order-0 block 释放。
 */
void buddy_free(page_t *page);
/*
 * 归还被上层分配器接管、因而覆盖了 page::buddy_priv 的完整 block。
 * page 必须是该 2^order block 的对齐首项；zone 由 buddy 根据 PFN 推导。
 */
void buddy_free_reclaimed_block(page_t *page, uint8_t order);

/* 计算 pfn 所在 zone（给定 order 数后是否会跨 zone） */
uint8_t buddy_calc_pfn_zone_id(uint64_t pfn, uint8_t order);

void buddy_dump_zone(int zone);

uint64_t buddy_total_pages(void);
uint64_t buddy_allocated_pages(void);
