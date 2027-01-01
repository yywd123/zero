#pragma once

#include <stdint.h>

#include <kernel/dma_domain.h>
#include <kernel/dma_object.h>

/*
 * 候选 typed DMA mapping token（host-only 切片）。
 *
 * token 把 domain、requester、DMA object、IOVA mapping、direction 和
 * owner_generation 绑定成一个可验证的消费凭证。它不触硬件、不占公共 ABI；
 * 生产接线仍必须把 token identity 与真实 claim/requester generation 关联。
 */

typedef enum dma_mapping_token_state {
	DMA_MAPPING_TOKEN_ACTIVE = 1,
	DMA_MAPPING_TOKEN_INVALIDATED = 2,
} dma_mapping_token_state_t;

typedef struct dma_mapping_token {
	dma_domain_t *domain;
	dma_object_t *object;
	uint64_t identity;
	uint64_t owner_generation;
	uint64_t object_identity;
	uint64_t iova;
	uint64_t length;
	uint16_t requester_id;
	dma_iova_direction_t direction;
	dma_mapping_token_state_t state;
} dma_mapping_token_t;

int dma_mapping_token_bind(dma_mapping_token_t *token,
		dma_domain_t *domain, dma_object_t *object,
		uint64_t identity, uint64_t owner_generation,
		uint16_t requester_id, uint64_t iova, uint64_t length);
int dma_mapping_token_validate(const dma_mapping_token_t *token);
int dma_mapping_token_invalidate(dma_mapping_token_t *token,
		uint64_t owner_generation);
dma_mapping_token_state_t dma_mapping_token_state(
		const dma_mapping_token_t *token);
