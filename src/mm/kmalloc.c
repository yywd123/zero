#include <mm/slub.h>
#include <mm/kmalloc.h>

static const uint16_t kmalloc_sizes[] = {
	16, 32, 64, 96, 128, 192, 256, 512, 1024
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
			slub_cache_t *c = slub_create_cache(
				kmalloc_sizes[i], kmalloc_sizes[i], cache_zones[t], NULL, NULL);
			kmalloc_caches[t][i] = c;
		}
	}
}

slub_cache_t *kmalloc_get_cache(uint16_t min_size, uint8_t flags) {
	int type = CACHE_NORMAL;
	if(flags & SLUB_DMA)   type = CACHE_DMA;
	if(flags & SLUB_DMA32) type = CACHE_DMA32;

	for(int i = 0; i < (int)N_KMALLOC; i++)
		if(kmalloc_sizes[i] >= min_size)
			return kmalloc_caches[type][i];
	return NULL;
}

void *kmalloc(uint16_t size, uint8_t flags) {
	slub_cache_t *cache = kmalloc_get_cache(size, flags);

	if (cache) return slub_allocate(cache);

	return NULL;
}

void kfree(void *p) {
	slub_free(p);
}