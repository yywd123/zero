/*
 * kmalloc 根据请求大小选择预建的 SLUB cache。
 * flags 使用 SLUB_DMA/SLUB_DMA32 选择物理 zone，普通分配使用 ZONE_NORMAL；
 * 两者互斥，未知位或冲突组合会被拒绝。
 * 请求超过 KMALLOC_MAX_OBJECT_SIZE 或底层内存不足时返回 NULL。
 * 通用 cache 使用对象尺寸的最大 2 次幂因子作为自然对齐；专用 SLUB cache 可请求
 * 96/192 等非 2 次幂对齐。
 * 详见 doc/learning/memory-layers.md
 */
#pragma once

#include <mm/slub.h>

#define KMALLOC_MAX_OBJECT_SIZE 2048

void kmalloc_init(void);

slub_cache_t *kmalloc_get_cache(size_t min_size, uint8_t flags);

/* 不分配大于 KMALLOC_MAX_OBJECT_SIZE 的对象，超限直接返回 NULL。 */
void *kmalloc(size_t size, uint8_t flags);
/* 与常见 free 契约一致，NULL 是允许的 no-op。 */
void kfree(void *p);
