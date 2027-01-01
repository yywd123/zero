#include "test.h"

#include <kernel/dma_domain.h>

static bool dma_domain_core_test(void) {
	dma_domain_t domain;
	TEST_CHECK(dma_domain_init(&domain, 0x1000, 0x5000, 7) == 0);
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_allow(&domain) == -EINVAL);
	TEST_CHECK(dma_domain_attach(&domain, 0x20, 8) == -EKEYREVOKED);
	TEST_CHECK(dma_domain_attach(&domain, 0x20, 7) == 0);
	TEST_CHECK(dma_domain_attach(&domain, 0x20, 7) == -EEXIST);
	TEST_CHECK(dma_domain_requester_count(&domain) == 1);

	uint64_t iova = 0;
	TEST_CHECK(dma_domain_map(&domain, 0x1000, 0,
		DMA_IOVA_DIR_BIDIRECTIONAL, &iova) == 0);
	TEST_CHECK(iova == 0x1000);
	TEST_CHECK(dma_domain_contains(&domain, iova, 0x1000,
		DMA_IOVA_DIR_TO_DEVICE));
	TEST_CHECK(dma_domain_allow(&domain) == 0);
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_ALLOWING);
	TEST_CHECK(dma_domain_allow(&domain) == -EALREADY);

	/* ALLOWING 时不能 attach/detach；必须先 block。 */
	TEST_CHECK(dma_domain_attach(&domain, 0x21, 7) == -EPERM);
	TEST_CHECK(dma_domain_detach(&domain, 0x20, 7) == -EPERM);
	TEST_CHECK(dma_domain_block(&domain) == 0);
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_detach(&domain, 0x20, 8) == -EKEYREVOKED);
	TEST_CHECK(dma_domain_detach(&domain, 0x20, 7) == 0);
	TEST_CHECK(dma_domain_requester_count(&domain) == 0);
	TEST_CHECK(dma_domain_detach(&domain, 0x20, 7) == -ENOENT);

	/* mapping 仍由 domain 的 generation 持有；allow 前也能 unmap。 */
	TEST_CHECK(dma_domain_unmap(&domain, iova, 0x1000) == 0);
	TEST_CHECK(!dma_domain_contains(&domain, iova, 0x1000,
		DMA_IOVA_DIR_BIDIRECTIONAL));

	TEST_CHECK(dma_domain_attach(&domain, 0x21, 7) == 0);
	TEST_CHECK(dma_domain_map(&domain, 0x1000, 0,
		DMA_IOVA_DIR_TO_DEVICE, &iova) == 0);
	dma_domain_quarantine(&domain);
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_QUARANTINED);
	TEST_CHECK(dma_domain_map(&domain, 0x1000, 0,
		DMA_IOVA_DIR_TO_DEVICE, &iova) == -EPERM);
	TEST_CHECK(dma_domain_unmap(&domain, 0x1000, 0x1000) == -EPERM);
	TEST_CHECK(dma_domain_allow(&domain) == -EPERM);
	TEST_CHECK(dma_domain_detach(&domain, 0x21, 7) == -EPERM);
	TEST_CHECK(!dma_domain_contains(&domain, 0x1000, 0x1000,
		DMA_IOVA_DIR_TO_DEVICE));
	return true;
}

bool dma_domain_test(void) {
	return dma_domain_core_test();
}
