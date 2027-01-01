#include <kernel/dma_iova.h>

#include <utils/memutils.h>
#include <zero/errno.h>

static bool page_aligned(uint64_t value) {
	return (value & (DMA_IOVA_PAGE_SIZE - 1U)) == 0;
}

static bool alignment_valid(uint64_t alignment) {
	if(alignment < DMA_IOVA_PAGE_SIZE) return false;
	return (alignment & (alignment - 1U)) == 0;
}

static bool direction_valid(dma_iova_direction_t direction) {
	return direction == DMA_IOVA_DIR_TO_DEVICE
		|| direction == DMA_IOVA_DIR_FROM_DEVICE
		|| direction == DMA_IOVA_DIR_BIDIRECTIONAL;
}

static bool direction_allows(dma_iova_direction_t mapping,
		dma_iova_direction_t required) {
	if(mapping == DMA_IOVA_DIR_BIDIRECTIONAL) return true;
	return mapping == required;
}

static bool align_up(uint64_t value, uint64_t alignment, uint64_t *out) {
	if(value > UINT64_MAX - (alignment - 1U)) return false;
	*out = (value + alignment - 1U) & ~(alignment - 1U);
	return true;
}

static bool range_end(uint64_t start, uint64_t length, uint64_t *end) {
	if(start > UINT64_MAX - length) return false;
	*end = start + length;
	return true;
}

int dma_iova_init(dma_iova_allocator_t *allocator, uint64_t base,
		uint64_t limit) {
	if(!allocator || !page_aligned(base) || !page_aligned(limit)
			|| base >= limit)
		return -EINVAL;
	memset(allocator, 0, sizeof(*allocator));
	allocator->base = base;
	allocator->limit = limit;
	return 0;
}

int dma_iova_allocate(dma_iova_allocator_t *allocator, uint64_t length,
		uint64_t alignment, uint64_t owner_generation,
		dma_iova_direction_t direction, uint64_t *out_iova) {
	if(!allocator || !out_iova || !page_aligned(length) || length == 0
			|| !direction_valid(direction)
			|| (alignment != 0 && !alignment_valid(alignment)))
		return -EINVAL;
	if(alignment == 0) alignment = DMA_IOVA_PAGE_SIZE;
	if(allocator->count >= DMA_IOVA_MAX_MAPPINGS) return -ENOSPC;

	uint64_t candidate = allocator->base;
	for(uint32_t i = 0; i < allocator->count; ++i) {
		const dma_iova_mapping_t *mapping = &allocator->mappings[i];
		if(!align_up(candidate, alignment, &candidate)) return -EOVERFLOW;
		uint64_t candidate_end = 0;
		if(!range_end(candidate, length, &candidate_end)) return -EOVERFLOW;
		uint64_t mapping_end = 0;
		if(!range_end(mapping->iova, mapping->length, &mapping_end))
			return -EOVERFLOW;
		if(candidate_end <= mapping->iova) break;
		if(candidate < mapping_end) candidate = mapping_end;
	}
	if(!align_up(candidate, alignment, &candidate)) return -EOVERFLOW;
	uint64_t candidate_end = 0;
	if(!range_end(candidate, length, &candidate_end)
			|| candidate_end > allocator->limit)
		return -ENOSPC;

	uint32_t insert = allocator->count;
	while(insert > 0
			&& allocator->mappings[insert - 1U].iova > candidate)
		--insert;
	for(uint32_t i = allocator->count; i > insert; --i)
		allocator->mappings[i] = allocator->mappings[i - 1U];
	allocator->mappings[insert] = (dma_iova_mapping_t) {
		.iova = candidate,
		.length = length,
		.owner_generation = owner_generation,
		.binding_identity = 0,
		.direction = direction,
	};
	allocator->count++;
	*out_iova = candidate;
	return 0;
}

int dma_iova_bind(dma_iova_allocator_t *allocator, uint64_t iova,
		uint64_t length, uint64_t owner_generation,
		uint64_t binding_identity) {
	if(!allocator || !page_aligned(iova) || !page_aligned(length)
			|| length == 0 || binding_identity == 0)
		return -EINVAL;
	for(uint32_t i = 0; i < allocator->count; ++i) {
		dma_iova_mapping_t *mapping = &allocator->mappings[i];
		if(mapping->iova != iova || mapping->length != length) continue;
		if(mapping->owner_generation != owner_generation)
			return -EKEYREVOKED;
		if(mapping->binding_identity != 0) return -EEXIST;
		mapping->binding_identity = binding_identity;
		return 0;
	}
	return -ENOENT;
}

int dma_iova_release(dma_iova_allocator_t *allocator, uint64_t iova,
		uint64_t length, uint64_t owner_generation) {
	if(!allocator || !page_aligned(iova) || !page_aligned(length)
			|| length == 0)
		return -EINVAL;
	for(uint32_t i = 0; i < allocator->count; ++i) {
		dma_iova_mapping_t *mapping = &allocator->mappings[i];
		if(mapping->iova != iova || mapping->length != length) continue;
		if(mapping->owner_generation != owner_generation) return -EKEYREVOKED;
		for(uint32_t j = i; j + 1U < allocator->count; ++j)
			allocator->mappings[j] = allocator->mappings[j + 1U];
		allocator->count--;
		memset(&allocator->mappings[allocator->count], 0,
			sizeof(allocator->mappings[allocator->count]));
		return 0;
	}
	return -ENOENT;
}

bool dma_iova_contains(const dma_iova_allocator_t *allocator, uint64_t iova,
		uint64_t length, uint64_t owner_generation,
		dma_iova_direction_t required_direction) {
	if(!allocator || !page_aligned(iova) || !page_aligned(length)
			|| length == 0 || !direction_valid(required_direction))
		return false;
	uint64_t request_end = 0;
	if(!range_end(iova, length, &request_end)) return false;
	for(uint32_t i = 0; i < allocator->count; ++i) {
		const dma_iova_mapping_t *mapping = &allocator->mappings[i];
		uint64_t mapping_end = 0;
		if(!range_end(mapping->iova, mapping->length, &mapping_end))
			return false;
		if(iova >= mapping->iova && request_end <= mapping_end
				&& mapping->owner_generation == owner_generation
				&& direction_allows(mapping->direction, required_direction))
			return true;
	}
	return false;
}

uint32_t dma_iova_mapping_count(const dma_iova_allocator_t *allocator) {
	return allocator ? allocator->count : 0;
}
