#include "test.h"

#include <kernel/dma_revoke.h>

#define DOMAIN_CHECK(condition)                                              \
	do {                                                                        \
		if(!(condition)) return -EIO;                                            \
	} while(0)

typedef struct domain_revoke_context {
	dma_domain_t *domain;
	dma_object_t *objects[2];
	char log[16];
	unsigned log_count;
	uint32_t pins;
	uint32_t unpins;
	int fail_step;
	bool drop_first_mapping;
	bool quarantine_first_object;
} domain_revoke_context_t;

static int fake_pin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)page_index;
	(void)direction;
	domain_revoke_context_t *ctx = context;
	ctx->pins++;
	return 0;
}

static void fake_unpin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)page_index;
	(void)direction;
	domain_revoke_context_t *ctx = context;
	ctx->unpins++;
	if(ctx->pins > 0) ctx->pins--;
}

static const dma_object_backend_t fake_ops = {
	.pin_page = fake_pin,
	.unpin_page = fake_unpin,
};

static int step(domain_revoke_context_t *ctx, char tag, int index) {
	if(ctx->log_count < sizeof(ctx->log)) ctx->log[ctx->log_count++] = tag;
	if(ctx->fail_step == index) return -EIO;
	return 0;
}

static int quiesce_driver(void *context) {
	domain_revoke_context_t *ctx = context;
	DOMAIN_CHECK(dma_domain_state(ctx->domain) == DMA_DOMAIN_BLOCKED);
	DOMAIN_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	DOMAIN_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 2);
	DOMAIN_CHECK(dma_object_pinned_pages(ctx->objects[0]) == 1);
	DOMAIN_CHECK(dma_object_pinned_pages(ctx->objects[1]) == 1);
	return step(ctx, 'q', 1);
}

static int mask_interrupt(void *context) {
	domain_revoke_context_t *ctx = context;
	DOMAIN_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	DOMAIN_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 2);
	return step(ctx, 'm', 2);
}

static int disable_bus_master(void *context) {
	domain_revoke_context_t *ctx = context;
	DOMAIN_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	DOMAIN_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 2);
	return step(ctx, 'd', 3);
}

static int stop_device(void *context) {
	domain_revoke_context_t *ctx = context;
	DOMAIN_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	DOMAIN_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 2);
	return step(ctx, 's', 4);
}

static int invalidate_iotlb(void *context) {
	domain_revoke_context_t *ctx = context;
	DOMAIN_CHECK(dma_domain_requester_count(ctx->domain) == 0);
	DOMAIN_CHECK(dma_iova_mapping_count(&ctx->domain->iova) == 2);
	DOMAIN_CHECK(dma_object_pinned_pages(ctx->objects[0]) == 1);
	DOMAIN_CHECK(dma_object_pinned_pages(ctx->objects[1]) == 1);
	int ret = step(ctx, 'i', 5);
	if(ret != 0) return ret;
	if(ctx->drop_first_mapping) {
		const dma_iova_mapping_t *mapping = &ctx->domain->iova.mappings[0];
		uint64_t iova = mapping->iova;
		uint64_t length = mapping->length;
		DOMAIN_CHECK(dma_iova_release(&ctx->domain->iova, iova, length,
			ctx->domain->owner_generation) == 0);
	}
	if(ctx->quarantine_first_object)
		DOMAIN_CHECK(dma_object_quarantine(ctx->objects[0]) == 0);
	return 0;
}

static const dma_revoke_ops_t revoke_ops = {
	.quiesce_driver = quiesce_driver,
	.mask_interrupt = mask_interrupt,
	.disable_bus_master = disable_bus_master,
	.stop_device = stop_device,
	.invalidate_iotlb = invalidate_iotlb,
};

static bool setup_domain_revoke(domain_revoke_context_t *ctx,
		dma_domain_t *domain, dma_object_t *objects,
		dma_revoke_entry_t entries[2]) {
	*ctx = (domain_revoke_context_t) { .domain = domain };
	ctx->objects[0] = &objects[0];
	ctx->objects[1] = &objects[1];
	TEST_CHECK(dma_domain_init(domain, 0x1000, 0x9000, 7) == 0);
	TEST_CHECK(dma_domain_attach(domain, 0x20, 7) == 0);
	TEST_CHECK(dma_domain_map(domain, 0x1000, 0,
		DMA_IOVA_DIR_TO_DEVICE, &entries[0].iova) == 0);
	TEST_CHECK(dma_domain_map(domain, 0x1000, 0,
		DMA_IOVA_DIR_BIDIRECTIONAL, &entries[1].iova) == 0);
	TEST_CHECK(dma_domain_allow(domain) == 0);
	TEST_CHECK(dma_object_create(&objects[0], &fake_ops, ctx, 1, 7, 0,
		0x1000, DMA_IOVA_DIR_TO_DEVICE) == 0);
	TEST_CHECK(dma_object_create(&objects[1], &fake_ops, ctx, 2, 7, 0x1000,
		0x1000, DMA_IOVA_DIR_BIDIRECTIONAL) == 0);
	entries[0].object = &objects[0];
	entries[0].length = 0x1000;
	entries[1].object = &objects[1];
	entries[1].length = 0x1000;
	TEST_CHECK(ctx->pins == 2 && ctx->unpins == 0);
	return true;
}

static bool domain_revoke_normal_test(void) {
	domain_revoke_context_t ctx;
	dma_domain_t domain;
	dma_object_t objects[2];
	dma_revoke_entry_t entries[2];
	TEST_CHECK(setup_domain_revoke(&ctx, &domain, objects, entries));

	dma_domain_revoke_t revoke;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 2, 7, 0x20,
		&ctx, &revoke_ops) == 0);
	TEST_CHECK(dma_domain_revoke_state(&revoke) == DMA_REVOKE_IDLE);
	TEST_CHECK(dma_domain_revoke_run(&revoke) == 0);
	TEST_CHECK(dma_domain_revoke_state(&revoke) == DMA_REVOKE_RELEASED);
	TEST_CHECK(ctx.log_count == 5);
	TEST_CHECK(ctx.log[0] == 'q' && ctx.log[1] == 'm' && ctx.log[2] == 'd'
		&& ctx.log[3] == 's' && ctx.log[4] == 'i');
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_requester_count(&domain) == 0);
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 0);
	TEST_CHECK(dma_object_state(&objects[0]) == DMA_OBJECT_RELEASED);
	TEST_CHECK(dma_object_state(&objects[1]) == DMA_OBJECT_RELEASED);
	TEST_CHECK(ctx.pins == 0 && ctx.unpins == 2);
	TEST_CHECK(dma_domain_revoke_run(&revoke) == -EALREADY);
	return true;
}

static bool domain_revoke_fault_test(void) {
	for(int failure = 1; failure <= 5; ++failure) {
		domain_revoke_context_t ctx;
		dma_domain_t domain;
		dma_object_t objects[2];
		dma_revoke_entry_t entries[2];
		TEST_CHECK(setup_domain_revoke(&ctx, &domain, objects, entries));
		ctx.fail_step = failure;
		dma_domain_revoke_t revoke;
		TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 2, 7,
			0x20, &ctx, &revoke_ops) == 0);
		TEST_CHECK(dma_domain_revoke_run(&revoke) == -EIO);
		TEST_CHECK(dma_domain_revoke_state(&revoke)
			== DMA_REVOKE_QUARANTINED);
		TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_QUARANTINED);
		TEST_CHECK(dma_object_state(&objects[0])
			== DMA_OBJECT_QUARANTINED);
		TEST_CHECK(dma_object_state(&objects[1])
			== DMA_OBJECT_QUARANTINED);
		TEST_CHECK(dma_object_pinned_pages(&objects[0]) == 1);
		TEST_CHECK(dma_object_pinned_pages(&objects[1]) == 1);
		TEST_CHECK(ctx.pins == 2 && ctx.unpins == 0);
		TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 2);
		TEST_CHECK(dma_domain_requester_count(&domain)
			== (failure < 5 ? 1u : 0u));
		unsigned calls = ctx.log_count;
		TEST_CHECK(dma_domain_revoke_run(&revoke) == -EPERM);
		TEST_CHECK(ctx.log_count == calls);
	}
	return true;
}

static bool domain_revoke_post_quiesce_failure_test(void) {
	domain_revoke_context_t ctx;
	dma_domain_t domain;
	dma_object_t objects[2];
	dma_revoke_entry_t entries[2];
	dma_domain_revoke_t revoke;

	/* unmap 阶段发现 mapping 已消失：不能继续 unmap/unpin 或发布 RELEASED。 */
	TEST_CHECK(setup_domain_revoke(&ctx, &domain, objects, entries));
	ctx.drop_first_mapping = true;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 2, 7, 0x20,
		&ctx, &revoke_ops) == 0);
	TEST_CHECK(dma_domain_revoke_run(&revoke) == -ENOENT);
	TEST_CHECK(dma_domain_revoke_state(&revoke) == DMA_REVOKE_QUARANTINED);
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_QUARANTINED);
	TEST_CHECK(dma_object_pinned_pages(&objects[0]) == 1);
	TEST_CHECK(dma_object_pinned_pages(&objects[1]) == 1);
	TEST_CHECK(ctx.pins == 2 && ctx.unpins == 0);

	/* unpin 阶段失败：已释放的不能伪装为整个 teardown RELEASED。 */
	TEST_CHECK(setup_domain_revoke(&ctx, &domain, objects, entries));
	ctx.quarantine_first_object = true;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 2, 7, 0x20,
		&ctx, &revoke_ops) == 0);
	TEST_CHECK(dma_domain_revoke_run(&revoke) == -EBUSY);
	TEST_CHECK(dma_domain_revoke_state(&revoke) == DMA_REVOKE_QUARANTINED);
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_QUARANTINED);
	TEST_CHECK(dma_object_state(&objects[0]) == DMA_OBJECT_QUARANTINED);
	TEST_CHECK(dma_object_state(&objects[1]) == DMA_OBJECT_QUARANTINED);
	TEST_CHECK(ctx.unpins == 0);
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 0);
	return true;
}

static bool domain_revoke_validation_test(void) {
	domain_revoke_context_t ctx;
	dma_domain_t domain;
	dma_object_t objects[2];
	dma_revoke_entry_t entries[2];
	TEST_CHECK(setup_domain_revoke(&ctx, &domain, objects, entries));
	dma_domain_revoke_t revoke;

	TEST_CHECK(dma_domain_revoke_init(NULL, &domain, entries, 2, 7, 0x20,
		&ctx, &revoke_ops) == -EINVAL);
	TEST_CHECK(dma_domain_revoke_init(&revoke, NULL, entries, 2, 7, 0x20,
		&ctx, &revoke_ops) == -EINVAL);
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, NULL, 2, 7, 0x20,
		&ctx, &revoke_ops) == -EINVAL);
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 0, 7, 0x20,
		&ctx, &revoke_ops) == -EINVAL);
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 2, 8, 0x20,
		&ctx, &revoke_ops) == -EKEYREVOKED);
	dma_revoke_ops_t missing = revoke_ops;
	missing.stop_device = NULL;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 2, 7, 0x20,
		&ctx, &missing) == -EINVAL);

	/* domain 中有额外 mapping：必须拒绝全量 teardown。 */
	uint64_t extra = 0;
	TEST_CHECK(dma_domain_map(&domain, 0x1000, 0,
		DMA_IOVA_DIR_TO_DEVICE, &extra) == 0);
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 2, 7, 0x20,
		&ctx, &revoke_ops) == -EBUSY);
	TEST_CHECK(dma_domain_unmap(&domain, extra, 0x1000) == 0);

	/* entries 少报 mapping：拒绝。 */
	dma_revoke_entry_t one = entries[0];
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, &one, 1, 7, 0x20,
		&ctx, &revoke_ops) == -EBUSY);
	dma_revoke_entry_t missing_entries[2] = { entries[0], entries[1] };
	missing_entries[1].iova += 0x1000;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, missing_entries, 2,
		7, 0x20, &ctx, &revoke_ops) == -ENOENT);

	/* duplicate object / 错误长度 / stale object generation。 */
	dma_revoke_entry_t duplicate[2] = { entries[0], entries[0] };
	duplicate[0].iova = entries[0].iova;
	duplicate[1].iova = entries[1].iova;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, duplicate, 2, 7,
		0x20, &ctx, &revoke_ops) == -EINVAL);
	dma_revoke_entry_t wrong_length[2] = { entries[0], entries[1] };
	wrong_length[0].length = 0x2000;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, wrong_length, 2, 7,
		0x20, &ctx, &revoke_ops) == -EINVAL);
	TEST_CHECK(dma_object_get(&objects[1]) == 0);
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries, 2, 7, 0x20,
		&ctx, &revoke_ops) == -EBUSY);
	TEST_CHECK(dma_object_release(&objects[1]) == 0);
	return true;
}

bool dma_domain_revoke_test(void) {
	return domain_revoke_normal_test()
		&& domain_revoke_fault_test()
		&& domain_revoke_post_quiesce_failure_test()
		&& domain_revoke_validation_test();
}
