#include <kernel/dma_mapping.h>

#include <utils/memutils.h>
#include <zero/errno.h>

static bool token_page_aligned(uint64_t value) {
	return (value & (DMA_IOVA_PAGE_SIZE - 1U)) == 0;
}

static bool token_requester_attached(const dma_domain_t *domain,
		uint16_t requester_id, uint64_t owner_generation) {
	for(uint32_t i = 0; i < domain->requester_count; ++i) {
		const dma_domain_requester_t *requester = &domain->requesters[i];
		if(requester->attached && requester->requester_id == requester_id
				&& requester->owner_generation == owner_generation)
			return true;
	}
	return false;
}

static const dma_iova_mapping_t *token_find_mapping(
		const dma_domain_t *domain, uint64_t iova, uint64_t length,
		uint64_t owner_generation) {
	for(uint32_t i = 0; i < domain->iova.count; ++i) {
		const dma_iova_mapping_t *mapping = &domain->iova.mappings[i];
		if(mapping->iova == iova && mapping->length == length
				&& mapping->owner_generation == owner_generation)
			return mapping;
	}
	return NULL;
}

static bool token_object_covers_direction(dma_iova_direction_t object_direction,
		dma_iova_direction_t mapping_direction) {
	if(mapping_direction == DMA_IOVA_DIR_BIDIRECTIONAL)
		return object_direction == DMA_IOVA_DIR_BIDIRECTIONAL;
	if(object_direction == DMA_IOVA_DIR_BIDIRECTIONAL)
		return true;
	return object_direction == mapping_direction;
}

int dma_mapping_token_bind(dma_mapping_token_t *token,
		dma_domain_t *domain, dma_object_t *object,
		uint64_t identity, uint64_t owner_generation,
		uint16_t requester_id, uint64_t iova, uint64_t length) {
	if(!token || !domain || !object || identity == 0
			|| !token_page_aligned(iova) || !token_page_aligned(length)
			|| length == 0)
		return -EINVAL;
	if(iova > UINT64_MAX - length) return -EOVERFLOW;
	if(domain->owner_generation != owner_generation
			|| object->owner_generation != owner_generation)
		return -EKEYREVOKED;
	if(domain->state == DMA_DOMAIN_QUARANTINED
			|| object->state != DMA_OBJECT_ACTIVE
			|| object->references == 0)
		return -EPERM;
	if(object->length != length) return -EINVAL;
	if(!token_requester_attached(domain, requester_id, owner_generation))
		return -ENOENT;
	const dma_iova_mapping_t *mapping = token_find_mapping(domain, iova,
		length, owner_generation);
	if(!mapping) return -ENOENT;
	if(!token_object_covers_direction(object->direction, mapping->direction))
		return -EPERM;
	int ret = dma_iova_bind(&domain->iova, iova, length, owner_generation,
		identity);
	if(ret != 0) return ret;

	memset(token, 0, sizeof(*token));
	token->domain = domain;
	token->object = object;
	token->identity = identity;
	token->owner_generation = owner_generation;
	token->object_identity = object->identity;
	token->iova = iova;
	token->length = length;
	token->requester_id = requester_id;
	token->direction = mapping->direction;
	token->state = DMA_MAPPING_TOKEN_ACTIVE;
	return 0;
}

int dma_mapping_token_validate(const dma_mapping_token_t *token) {
	if(!token || !token->domain || !token->object)
		return -EINVAL;
	if(token->state != DMA_MAPPING_TOKEN_ACTIVE)
		return -EPERM;
	const dma_domain_t *domain = token->domain;
	const dma_object_t *object = token->object;
	if(domain->owner_generation != token->owner_generation
			|| object->owner_generation != token->owner_generation
			|| object->identity != token->object_identity)
		return -EKEYREVOKED;
	if(domain->state == DMA_DOMAIN_QUARANTINED
			|| object->state != DMA_OBJECT_ACTIVE
			|| object->references == 0)
		return -EPERM;
	if(object->length != token->length) return -EKEYREVOKED;
	if(!token_requester_attached(domain, token->requester_id,
			token->owner_generation))
		return -ENOENT;
	const dma_iova_mapping_t *mapping = token_find_mapping(domain,
		token->iova, token->length, token->owner_generation);
	if(!mapping) return -ENOENT;
	if(mapping->binding_identity != token->identity)
		return -EKEYREVOKED;
	if(mapping->direction != token->direction
			|| !token_object_covers_direction(object->direction,
				mapping->direction))
		return -EPERM;
	return 0;
}

int dma_mapping_token_invalidate(dma_mapping_token_t *token,
		uint64_t owner_generation) {
	if(!token) return -EINVAL;
	if(token->owner_generation != owner_generation)
		return -EKEYREVOKED;
	if(token->state == DMA_MAPPING_TOKEN_INVALIDATED)
		return 0;
	if(token->state != DMA_MAPPING_TOKEN_ACTIVE)
		return -EPERM;
	token->state = DMA_MAPPING_TOKEN_INVALIDATED;
	return 0;
}

dma_mapping_token_state_t dma_mapping_token_state(
		const dma_mapping_token_t *token) {
	return token ? token->state : DMA_MAPPING_TOKEN_INVALIDATED;
}
