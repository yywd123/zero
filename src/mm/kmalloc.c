/*
 * kmalloc -- 内核堆分配的通用入口
 *
 * 职责: 根据请求大小和 flags 选择 SLUB cache 和 memory zone,
 *       隐藏底层 buddy + SLUB 的实现细节
 *
 * 预定义大小: 16, 32, 64, 96, 128, 192, 256, 512, 1024, 2048 字节
 * 超出最大预定义大小的请求返回 NULL
 *
 * 详见 doc/learning/memory-layers.md
 */
#include <mm/slub.h>
#include <mm/kmalloc.h>

#include <kernel/panic.h>

static const uint16_t kmalloc_sizes[] = {
	16, 32, 64, 96, 128, 192, 256, 512, 1024, 2048
};

enum { CACHE_NORMAL, CACHE_DMA32, CACHE_DMA, NR_CACHE_TYPES };

static const uint8_t cache_zones[NR_CACHE_TYPES] = {
	[CACHE_NORMAL] = ZONE_NORMAL,
	[CACHE_DMA32]  = ZONE_DMA32,
	[CACHE_DMA]    = ZONE_DMA,
};

#define N_KMALLOC (sizeof(kmalloc_sizes) / sizeof(kmalloc_sizes[0]))

static slub_cache_t *kmalloc_caches[NR_CACHE_TYPES][N_KMALLOC];

void kmalloc_init(void) {
	for(int t = 0; t < NR_CACHE_TYPES; t++) {
		for(int i = 0; i < (int)N_KMALLOC; i++) {
			uint16_t size = kmalloc_sizes[i];
			uint16_t align = size & (uint16_t)-size;
			slub_cache_t *c = slub_create_cache(
				size, align, cache_zones[t], NULL, NULL);
			if(!c)
				panic("kmalloc: failed to create cache size=%u zone=%u",
					size, cache_zones[t]);
			kmalloc_caches[t][i] = c;
		}
	}
}

slub_cache_t *kmalloc_get_cache(size_t min_size, uint8_t flags) {
	if(flags & ~(SLUB_DMA | SLUB_DMA32)) return NULL;
	if((flags & (SLUB_DMA | SLUB_DMA32)) == (SLUB_DMA | SLUB_DMA32))
		return NULL;

	int type = CACHE_NORMAL;
	if(flags & SLUB_DMA)   type = CACHE_DMA;
	if(flags & SLUB_DMA32) type = CACHE_DMA32;

	for(int i = 0; i < (int)N_KMALLOC; i++)
		if(kmalloc_sizes[i] >= min_size)
			return kmalloc_caches[type][i];
	return NULL;
}

void *kmalloc(size_t size, uint8_t flags) {
	if(size == 0 || size > KMALLOC_MAX_OBJECT_SIZE) return NULL;

	slub_cache_t *cache = kmalloc_get_cache(size, flags);

	if (cache) return slub_allocate(cache);

	return NULL;
}

void kfree(void *p) {
	if(!p) return;
	slub_free(p);
}
