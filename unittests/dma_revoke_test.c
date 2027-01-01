#include "test.h"

#include <kernel/dma_revoke.h>

typedef struct revoke_context {
	dma_domain_t *domain;
	dma_object_t *object;
	char log[16];
	unsigned log_count;
	uint32_t pins;
	uint32_t unpins;
	int fail_step;
} revoke_context_t;

static int fake_pin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)page_index;
	(void)direction;
	revoke_context_t *ctx = context;
	ctx->pins++;
	return 0;
}

static void fake_unpin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)page_index;
	(void)direction;
	revoke_context_t *ctx = context;
	ctx->unpins++;
	if(ctx->pins > 0) ctx->pins--;
}

static const dma_object_backend_t fake_ops = {
	.pin_page = fake_pin,
	.unpin_page = fake_unpin,
};

static int step(revoke_context_t *ctx, char tag, int index) {
	if(ctx->log_count < sizeof(ctx->log)) ctx->log[ctx->log_count++] = tag;
	if(ctx->fail_step == index) return -EIO;
	return 0;
}

static int quiesce_driver(void *context) {
	revoke_context_t *ctx = context;
	/* 新 I/O 已停；driver/本地 TLB 撤销时，requester 和 mapping 仍在。 */
	TEST_CHECK(dma_domain_state(ctx->domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	TEST_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 1);
	TEST_CHECK(dma_object_pinned_pages(ctx->object) == 1);
	return step(ctx, 'q', 1);
}

static int mask_interrupt(void *context) {
	revoke_context_t *ctx = context;
	TEST_CHECK(dma_domain_state(ctx->domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	TEST_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 1);
	TEST_CHECK(dma_object_pinned_pages(ctx->object) == 1);
	return step(ctx, 'm', 2);
}

static int disable_bus_master(void *context) {
	revoke_context_t *ctx = context;
	TEST_CHECK(dma_domain_state(ctx->domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	TEST_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 1);
	TEST_CHECK(dma_object_pinned_pages(ctx->object) == 1);
	return step(ctx, 'd', 3);
}

static int stop_device(void *context) {
	revoke_context_t *ctx = context;
	TEST_CHECK(dma_domain_state(ctx->domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	TEST_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 1);
	TEST_CHECK(dma_object_pinned_pages(ctx->object) == 1);
	return step(ctx, 's', 4);
}

static int invalidate_iotlb(void *context) {
	revoke_context_t *ctx = context;
	/* requester 已 detach，但 unmap/unpin 必须等 IOTLB completion 之后。 */
	TEST_CHECK(dma_domain_state(ctx->domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_requester_count(ctx->domain) == 0);
	TEST_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 1);
	TEST_CHECK(dma_object_pinned_pages(ctx->object) == 1);
	return step(ctx, 'i', 5);
}

static const dma_revoke_ops_t revoke_ops = {
	.quiesce_driver = quiesce_driver,
	.mask_interrupt = mask_interrupt,
	.disable_bus_master = disable_bus_master,
	.stop_device = stop_device,
	.invalidate_iotlb = invalidate_iotlb,
};

static uint64_t setup_revoke(revoke_context_t *ctx, dma_domain_t *domain,
		dma_object_t *object) {
	ctx->domain = domain;
	ctx->object = object;
	ctx->log_count = 0;
	ctx->pins = 0;
	ctx->unpins = 0;
	ctx->fail_step = 0;
	TEST_CHECK(dma_domain_init(domain, 0x1000, 0x5000, 7) == 0);
	TEST_CHECK(dma_domain_attach(domain, 0x20, 7) == 0);
	uint64_t iova = 0;
	TEST_CHECK(dma_domain_map(domain, 0x1000, 0, DMA_IOVA_DIR_BIDIRECTIONAL,
		&iova) == 0);
	TEST_CHECK(dma_domain_allow(domain) == 0);
	TEST_CHECK(dma_object_create(object, &fake_ops, ctx, 1, 7, 0, 0x1000,
		DMA_IOVA_DIR_BIDIRECTIONAL) == 0);
	TEST_CHECK(ctx->pins == 1);
	return iova;
}

static bool dma_revoke_normal_test(void) {
	revoke_context_t ctx;
	dma_domain_t domain;
	dma_object_t object;
	uint64_t iova = setup_revoke(&ctx, &domain, &object);

	dma_revoke_t revoke;
	TEST_CHECK(dma_revoke_init(&revoke, &domain, &object, 7, 0x20, iova,
		0x1000, &ctx, &revoke_ops) == 0);
	TEST_CHECK(dma_revoke_state(&revoke) == DMA_REVOKE_IDLE);
	TEST_CHECK(dma_revoke_run(&revoke) == 0);
	TEST_CHECK(dma_revoke_state(&revoke) == DMA_REVOKE_RELEASED);
	TEST_CHECK(ctx.log_count == 5);
	TEST_CHECK(ctx.log[0] == 'q' && ctx.log[1] == 'm' && ctx.log[2] == 'd'
		&& ctx.log[3] == 's' && ctx.log[4] == 'i');
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_requester_count(&domain) == 0);
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 0);
	TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_RELEASED);
	TEST_CHECK(dma_object_references(&object) == 0);
	TEST_CHECK(dma_object_pinned_pages(&object) == 0);
	TEST_CHECK(ctx.pins == 0 && ctx.unpins == 1);
	TEST_CHECK(dma_revoke_run(&revoke) == -EALREADY);
	return true;
}

static bool dma_revoke_fault_test(void) {
	for(int failure = 1; failure <= 5; ++failure) {
		revoke_context_t ctx;
		dma_domain_t domain;
		dma_object_t object;
		uint64_t iova = setup_revoke(&ctx, &domain, &object);
		ctx.fail_step = failure;
		dma_revoke_t revoke;
		TEST_CHECK(dma_revoke_init(&revoke, &domain, &object, 7, 0x20,
			iova, 0x1000, &ctx, &revoke_ops) == 0);
		TEST_CHECK(dma_revoke_run(&revoke) == -EIO);
		TEST_CHECK(dma_revoke_state(&revoke) == DMA_REVOKE_QUARANTINED);
		TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_QUARANTINED);
		TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_QUARANTINED);
		TEST_CHECK(dma_object_pinned_pages(&object) == 1);
		TEST_CHECK(ctx.pins == 1 && ctx.unpins == 0);
		TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 1);
		TEST_CHECK(dma_domain_requester_count(&domain) ==
			(failure < 5 ? 1u : 0u));
		unsigned calls = ctx.log_count;
		TEST_CHECK(dma_revoke_run(&revoke) == -EPERM);
		TEST_CHECK(ctx.log_count == calls);
	}
	return true;
}

static bool dma_revoke_no_irq_test(void) {
	revoke_context_t ctx;
	dma_domain_t domain;
	dma_object_t object;
	uint64_t iova = setup_revoke(&ctx, &domain, &object);
	dma_revoke_ops_t ops = revoke_ops;
	ops.mask_interrupt = NULL;
	dma_revoke_t revoke;
	TEST_CHECK(dma_revoke_init(&revoke, &domain, &object, 7, 0x20, iova,
		0x1000, &ctx, &ops) == 0);
	TEST_CHECK(dma_revoke_run(&revoke) == 0);
	TEST_CHECK(ctx.log_count == 4);
	TEST_CHECK(ctx.log[0] == 'q' && ctx.log[1] == 'd'
		&& ctx.log[2] == 's' && ctx.log[3] == 'i');
	return true;
}

static bool dma_revoke_validation_test(void) {
	revoke_context_t ctx;
	dma_domain_t domain;
	dma_object_t object;
	uint64_t iova = setup_revoke(&ctx, &domain, &object);
	dma_revoke_t revoke;

	TEST_CHECK(dma_revoke_init(NULL, &domain, &object, 7, 0x20, iova, 0x1000,
		&ctx, &revoke_ops) == -EINVAL);
	dma_revoke_ops_t missing = revoke_ops;
	missing.disable_bus_master = NULL;
	TEST_CHECK(dma_revoke_init(&revoke, &domain, &object, 7, 0x20, iova,
		0x1000, &ctx, &missing) == -EINVAL);
	TEST_CHECK(dma_revoke_init(&revoke, &domain, &object, 8, 0x20, iova,
		0x1000, &ctx, &revoke_ops) == -EKEYREVOKED);
	TEST_CHECK(dma_revoke_init(&revoke, &domain, &object, 7, 0x20, iova,
		0x2000, &ctx, &revoke_ops) == -ENOENT);

	TEST_CHECK(dma_object_get(&object) == 0);
	TEST_CHECK(dma_revoke_init(&revoke, &domain, &object, 7, 0x20, iova,
		0x1000, &ctx, &revoke_ops) == -EBUSY);
	TEST_CHECK(dma_object_release(&object) == 0);
	TEST_CHECK(ctx.unpins == 0 && ctx.pins == 1);

	/* 错误 requester id 会让 detach 失败：必须 quarantine 并保留 pins/mapping。 */
	ctx.fail_step = 0;
	TEST_CHECK(dma_revoke_init(&revoke, &domain, &object, 7, 0x21, iova,
		0x1000, &ctx, &revoke_ops) == 0);
	TEST_CHECK(dma_revoke_run(&revoke) == -ENOENT);
	TEST_CHECK(dma_revoke_state(&revoke) == DMA_REVOKE_QUARANTINED);
	TEST_CHECK(dma_object_pinned_pages(&object) == 1);
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 1);
	TEST_CHECK(ctx.log_count == 4);
	return true;
}

bool dma_revoke_test(void) {
	return dma_revoke_normal_test()
		&& dma_revoke_fault_test()
		&& dma_revoke_no_irq_test()
		&& dma_revoke_validation_test();
}
