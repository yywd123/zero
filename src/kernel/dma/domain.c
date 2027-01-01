#include <kernel/dma_domain.h>

#include <utils/memutils.h>
#include <zero/errno.h>

static dma_domain_requester_t *find_requester(dma_domain_t *domain,
		uint16_t requester_id) {
	for(uint32_t i = 0; i < domain->requester_count; ++i)
		if(domain->requesters[i].attached
				&& domain->requesters[i].requester_id == requester_id)
			return &domain->requesters[i];
	return NULL;
}

int dma_domain_init(dma_domain_t *domain, uint64_t iova_base,
		uint64_t iova_limit, uint64_t owner_generation) {
	if(!domain) return -EINVAL;
	memset(domain, 0, sizeof(*domain));
	int ret = dma_iova_init(&domain->iova, iova_base, iova_limit);
	if(ret != 0) return ret;
	domain->owner_generation = owner_generation;
	domain->state = DMA_DOMAIN_BLOCKED;
	return 0;
}

int dma_domain_attach(dma_domain_t *domain, uint16_t requester_id,
		uint64_t owner_generation) {
	if(!domain) return -EINVAL;
	if(domain->state == DMA_DOMAIN_QUARANTINED) return -EPERM;
	if(domain->state != DMA_DOMAIN_BLOCKED) return -EPERM;
	if(owner_generation != domain->owner_generation) return -EKEYREVOKED;
	if(find_requester(domain, requester_id)) return -EEXIST;
	if(domain->requester_count >= DMA_DOMAIN_MAX_REQUESTERS)
		return -ENOSPC;
	domain->requesters[domain->requester_count++] = (dma_domain_requester_t) {
		.requester_id = requester_id,
		.owner_generation = owner_generation,
		.attached = true,
	};
	return 0;
}

int dma_domain_detach(dma_domain_t *domain, uint16_t requester_id,
		uint64_t owner_generation) {
	if(!domain) return -EINVAL;
	if(domain->state != DMA_DOMAIN_BLOCKED) return -EPERM;
	dma_domain_requester_t *requester = find_requester(domain, requester_id);
	if(!requester) return -ENOENT;
	if(requester->owner_generation != owner_generation) return -EKEYREVOKED;
	uint32_t index = (uint32_t)(requester - domain->requesters);
	for(uint32_t i = index; i + 1U < domain->requester_count; ++i)
		domain->requesters[i] = domain->requesters[i + 1U];
	domain->requester_count--;
	memset(&domain->requesters[domain->requester_count], 0,
		sizeof(domain->requesters[domain->requester_count]));
	return 0;
}

int dma_domain_map(dma_domain_t *domain, uint64_t length, uint64_t alignment,
		dma_iova_direction_t direction, uint64_t *out_iova) {
	if(!domain) return -EINVAL;
	if(domain->state == DMA_DOMAIN_QUARANTINED) return -EPERM;
	return dma_iova_allocate(&domain->iova, length, alignment,
		domain->owner_generation, direction, out_iova);
}

int dma_domain_unmap(dma_domain_t *domain, uint64_t iova, uint64_t length) {
	if(!domain) return -EINVAL;
	if(domain->state == DMA_DOMAIN_QUARANTINED) return -EPERM;
	return dma_iova_release(&domain->iova, iova, length,
		domain->owner_generation);
}

int dma_domain_allow(dma_domain_t *domain) {
	if(!domain) return -EINVAL;
	if(domain->state == DMA_DOMAIN_QUARANTINED) return -EPERM;
	if(domain->state == DMA_DOMAIN_ALLOWING) return -EALREADY;
	if(domain->requester_count == 0) return -EINVAL;
	domain->state = DMA_DOMAIN_ALLOWING;
	return 0;
}

int dma_domain_block(dma_domain_t *domain) {
	if(!domain) return -EINVAL;
	if(domain->state == DMA_DOMAIN_QUARANTINED) return -EPERM;
	domain->state = DMA_DOMAIN_BLOCKED;
	return 0;
}

void dma_domain_quarantine(dma_domain_t *domain) {
	if(domain) domain->state = DMA_DOMAIN_QUARANTINED;
}

dma_domain_state_t dma_domain_state(const dma_domain_t *domain) {
	return domain ? domain->state : DMA_DOMAIN_QUARANTINED;
}

uint32_t dma_domain_requester_count(const dma_domain_t *domain) {
	return domain ? domain->requester_count : 0;
}

bool dma_domain_contains(const dma_domain_t *domain, uint64_t iova,
		uint64_t length, dma_iova_direction_t required_direction) {
	if(!domain || domain->state == DMA_DOMAIN_QUARANTINED) return false;
	return dma_iova_contains(&domain->iova, iova, length,
		domain->owner_generation, required_direction);
}
