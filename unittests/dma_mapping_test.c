#include "test.h"

#include <kernel/dma_mapping.h>

#include <utils/memutils.h>

#define TOKEN_FAKE_PAGES 8U

typedef struct token_fake_backend {
	uint32_t pins[TOKEN_FAKE_PAGES];
} token_fake_backend_t;

static int token_fake_pin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)direction;
	token_fake_backend_t *backend = context;
	if(page_index >= TOKEN_FAKE_PAGES) return -ERANGE;
	backend->pins[page_index]++;
	return 0;
}

static void token_fake_unpin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)direction;
	token_fake_backend_t *backend = context;
	if(page_index < TOKEN_FAKE_PAGES && backend->pins[page_index] > 0)
		backend->pins[page_index]--;
}

static const dma_object_backend_t token_fake_ops = {
	.pin_page = token_fake_pin,
	.unpin_page = token_fake_unpin,
};

static bool token_setup(token_fake_backend_t *backend, dma_domain_t *domain,
		dma_object_t *object, uint64_t object_identity,
		uint64_t object_generation, dma_iova_direction_t object_direction,
		dma_iova_direction_t mapping_direction, uint64_t object_length,
		uint64_t mapping_length, uint64_t *out_iova) {
	memset(backend, 0, sizeof(*backend));
	TEST_CHECK(dma_domain_init(domain, 0x1000, 0x5000, 7) == 0);
	TEST_CHECK(dma_object_create(object, &token_fake_ops, backend,
		object_identity, object_generation, 0, object_length,
		object_direction) == 0);
	TEST_CHECK(dma_domain_attach(domain, 0x20, 7) == 0);
	TEST_CHECK(dma_domain_map(domain, mapping_length, 0,
		mapping_direction, out_iova) == 0);
	return true;
}

static bool token_normal_lifecycle_test(void) {
	token_fake_backend_t backend;
	dma_domain_t domain;
	dma_object_t object;
	uint64_t iova = 0;
	TEST_CHECK(token_setup(&backend, &domain, &object, 0x11, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	dma_mapping_token_t token;
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 0x99, 7,
		0x20, iova, 0x1000) == 0);
	TEST_CHECK(dma_mapping_token_state(&token) == DMA_MAPPING_TOKEN_ACTIVE);
	TEST_CHECK(dma_mapping_token_validate(&token) == 0);
	TEST_CHECK(token.direction == DMA_IOVA_DIR_TO_DEVICE);
	TEST_CHECK(token.object_identity == 0x11);
	TEST_CHECK(domain.iova.mappings[0].binding_identity == 0x99);

	dma_mapping_token_t second;
	TEST_CHECK(dma_mapping_token_bind(&second, &domain, &object, 0x9a, 7,
		0x20, iova, 0x1000) == -EEXIST);
	TEST_CHECK(dma_mapping_token_invalidate(&token, 8) == -EKEYREVOKED);
	TEST_CHECK(dma_mapping_token_validate(&token) == 0);
	TEST_CHECK(dma_mapping_token_invalidate(&token, 7) == 0);
	TEST_CHECK(dma_mapping_token_state(&token)
		== DMA_MAPPING_TOKEN_INVALIDATED);
	TEST_CHECK(dma_mapping_token_validate(&token) == -EPERM);
	TEST_CHECK(dma_mapping_token_invalidate(&token, 7) == 0);
	return true;
}

static bool token_bind_validation_test(void) {
	token_fake_backend_t backend;
	dma_domain_t domain;
	dma_object_t object;
	uint64_t iova = 0;
	dma_mapping_token_t token;

	TEST_CHECK(token_setup(&backend, &domain, &object, 0x11, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_mapping_token_bind(NULL, &domain, &object, 1, 7,
		0x20, iova, 0x1000) == -EINVAL);
	TEST_CHECK(dma_mapping_token_bind(&token, NULL, &object, 1, 7,
		0x20, iova, 0x1000) == -EINVAL);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, NULL, 1, 7,
		0x20, iova, 0x1000) == -EINVAL);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 0, 7,
		0x20, iova, 0x1000) == -EINVAL);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova + 1, 0x1000) == -EINVAL);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova, 0x1001) == -EINVAL);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 8,
		0x20, iova, 0x1000) == -EKEYREVOKED);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x21, iova, 0x1000) == -ENOENT);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova + 0x1000, 0x1000) == -ENOENT);

	/* object 权限不能小于 mapping 权限。 */
	TEST_CHECK(token_setup(&backend, &domain, &object, 0x12, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_BIDIRECTIONAL,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova, 0x1000) == -EPERM);
	TEST_CHECK(token_setup(&backend, &domain, &object, 0x13, 7,
		DMA_IOVA_DIR_BIDIRECTIONAL, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova, 0x1000) == 0);
	TEST_CHECK(token_setup(&backend, &domain, &object, 0x14, 7,
		DMA_IOVA_DIR_FROM_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova, 0x1000) == -EPERM);
	TEST_CHECK(token_setup(&backend, &domain, &object, 0x15, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x2000, &iova));
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova, 0x2000) == -EINVAL);

	TEST_CHECK(token_setup(&backend, &domain, &object, 0x16, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_domain_detach(&domain, 0x20, 7) == 0);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova, 0x1000) == -ENOENT);

	TEST_CHECK(token_setup(&backend, &domain, &object, 0x17, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	dma_domain_quarantine(&domain);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova, 0x1000) == -EPERM);
	TEST_CHECK(token_setup(&backend, &domain, &object, 0x18, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_object_quarantine(&object) == 0);
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 1, 7,
		0x20, iova, 0x1000) == -EPERM);
	return true;
}

static bool token_stale_validation_test(void) {
	token_fake_backend_t backend;
	dma_domain_t domain;
	dma_object_t object;
	uint64_t iova = 0;
	dma_mapping_token_t token;
	TEST_CHECK(token_setup(&backend, &domain, &object, 0x21, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 0x77, 7,
		0x20, iova, 0x1000) == 0);
	TEST_CHECK(dma_mapping_token_validate(&token) == 0);

	TEST_CHECK(dma_domain_detach(&domain, 0x20, 7) == 0);
	TEST_CHECK(dma_mapping_token_validate(&token) == -ENOENT);
	TEST_CHECK(dma_domain_attach(&domain, 0x20, 7) == 0);
	TEST_CHECK(dma_mapping_token_validate(&token) == 0);

	object.identity = 0x22;
	TEST_CHECK(dma_mapping_token_validate(&token) == -EKEYREVOKED);
	object.identity = 0x21;
	TEST_CHECK(dma_mapping_token_validate(&token) == 0);

	/* 同一 IOVA 被 unmap/remap 后，旧 token 不能靠数值相等继续生效。 */
	TEST_CHECK(dma_domain_unmap(&domain, iova, 0x1000) == 0);
	TEST_CHECK(dma_mapping_token_validate(&token) == -ENOENT);
	uint64_t remapped = 0;
	TEST_CHECK(dma_domain_map(&domain, 0x1000, 0,
		DMA_IOVA_DIR_TO_DEVICE, &remapped) == 0);
	TEST_CHECK(remapped == iova);
	TEST_CHECK(dma_mapping_token_validate(&token) == -EKEYREVOKED);
	dma_object_t second;
	TEST_CHECK(dma_object_create(&second, &token_fake_ops, &backend,
		0x31, 7, 0, 0x1000, DMA_IOVA_DIR_TO_DEVICE) == 0);
	dma_mapping_token_t new_token;
	TEST_CHECK(dma_mapping_token_bind(&new_token, &domain, &second, 0x78,
		7, 0x20, remapped, 0x1000) == 0);
	TEST_CHECK(dma_mapping_token_validate(&new_token) == 0);
	TEST_CHECK(dma_mapping_token_validate(&token) == -EKEYREVOKED);

	TEST_CHECK(token_setup(&backend, &domain, &object, 0x41, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 0x81, 7,
		0x20, iova, 0x1000) == 0);
	TEST_CHECK(dma_object_quarantine(&object) == 0);
	TEST_CHECK(dma_mapping_token_validate(&token) == -EPERM);

	TEST_CHECK(token_setup(&backend, &domain, &object, 0x42, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 0x82, 7,
		0x20, iova, 0x1000) == 0);
	dma_domain_quarantine(&domain);
	TEST_CHECK(dma_mapping_token_validate(&token) == -EPERM);

	TEST_CHECK(token_setup(&backend, &domain, &object, 0x43, 7,
		DMA_IOVA_DIR_TO_DEVICE, DMA_IOVA_DIR_TO_DEVICE,
		0x1000, 0x1000, &iova));
	TEST_CHECK(dma_mapping_token_bind(&token, &domain, &object, 0x83, 7,
		0x20, iova, 0x1000) == 0);
	TEST_CHECK(dma_object_release(&object) == 0);
	TEST_CHECK(dma_mapping_token_validate(&token) == -EPERM);
	return true;
}

bool dma_mapping_test(void) {
	return token_normal_lifecycle_test()
		&& token_bind_validation_test()
		&& token_stale_validation_test();
}
