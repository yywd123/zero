#include <kernel/vtd_allowing_runtime.h>

#include <utils/memutils.h>

#include "test.h"

#define RT_PAGE_BASE UINT64_C(0x200000)
#define RT_PAGE_COUNT 64U
#define RT_PAGE_SIZE 4096U
#define RT_OWNER_GENERATION UINT64_C(0x11)

static _Alignas(4096) uint8_t rt_pages[RT_PAGE_COUNT][RT_PAGE_SIZE];
static unsigned rt_next_page;
static int rt_live_pages;

static void rt_reset_pages(void) {
	rt_next_page = 0;
	rt_live_pages = 0;
}

static int rt_allocate(void *private, uintptr_t *out_physical,
		void **out_virtual) {
	(void)private;
	if(rt_next_page >= RT_PAGE_COUNT) return -ENOMEM;
	unsigned page = rt_next_page++;
	*out_physical = RT_PAGE_BASE + (uintptr_t)page * RT_PAGE_SIZE;
	*out_virtual = rt_pages[page];
	rt_live_pages++;
	return 0;
}

static void rt_free(void *private, uintptr_t physical, void *virtual_address) {
	(void)private;
	(void)physical;
	(void)virtual_address;
	rt_live_pages--;
}

static vtd_table_page_allocator_t rt_allocator = {
	.allocate = rt_allocate,
	.free = rt_free,
};

typedef struct fake_context {
	bool ready;
	int fail_ready;
	int fail_read;
	int fail_write;
	int fail_blocked;
	int fail_writeback;
	int fail_invalidate_context;
	int fail_invalidate_iotlb;
	bool corrupt_write;
	uint64_t current_low;
	uint64_t current_high;
	uint64_t blocked_low;
	uint64_t blocked_high;
	unsigned read_calls;
	unsigned write_calls;
	unsigned blocked_calls;
	unsigned writeback_calls;
	unsigned invalidate_context_calls;
	unsigned invalidate_iotlb_calls;
	uint16_t last_invalidate_domain;
	char log[128];
	unsigned log_count;
} fake_context_t;

static void fc_log(fake_context_t *ctx, char event) {
	if(ctx->log_count < sizeof(ctx->log))
		ctx->log[ctx->log_count++] = event;
}

static int fc_ready(void *private, size_t unit) {
	fake_context_t *ctx = private;
	(void)unit;
	fc_log(ctx, 'r');
	if(ctx->fail_ready) return -EIO;
	return ctx->ready ? 0 : -EPERM;
}

static int fc_read(void *private, size_t unit, uint16_t requester_id,
		uint64_t *low, uint64_t *high) {
	fake_context_t *ctx = private;
	(void)unit;
	(void)requester_id;
	ctx->read_calls++;
	fc_log(ctx, 'R');
	if(ctx->fail_read) return -EIO;
	*low = ctx->current_low;
	*high = ctx->current_high;
	return 0;
}

static int fc_write(void *private, size_t unit, uint16_t requester_id,
		uint64_t low, uint64_t high) {
	fake_context_t *ctx = private;
	(void)unit;
	(void)requester_id;
	ctx->write_calls++;
	fc_log(ctx, 'W');
	if(ctx->fail_write) return -EIO;
	ctx->current_low = low;
	ctx->current_high = high;
	if(ctx->corrupt_write) {
		ctx->current_low ^= UINT64_C(0x1000);
		ctx->corrupt_write = false;
	}
	return 0;
}

static int fc_blocked(void *private, size_t unit, uint16_t requester_id,
		uint64_t *low, uint64_t *high) {
	fake_context_t *ctx = private;
	(void)unit;
	(void)requester_id;
	ctx->blocked_calls++;
	fc_log(ctx, 'B');
	if(ctx->fail_blocked) return -EIO;
	*low = ctx->blocked_low;
	*high = ctx->blocked_high;
	return 0;
}

static int fc_writeback(void *private, const void *virtual_address,
		size_t size) {
	fake_context_t *ctx = private;
	ctx->writeback_calls++;
	fc_log(ctx, 'w');
	if(ctx->fail_writeback) return -EIO;
	return virtual_address && size ? 0 : -EINVAL;
}

static int fc_invalidate_context(void *private, size_t unit) {
	fake_context_t *ctx = private;
	(void)unit;
	ctx->invalidate_context_calls++;
	fc_log(ctx, 'c');
	return ctx->fail_invalidate_context ? -EIO : 0;
}

static int fc_invalidate_iotlb(void *private, size_t unit,
		uint16_t domain_id) {
	fake_context_t *ctx = private;
	(void)unit;
	ctx->invalidate_iotlb_calls++;
	ctx->last_invalidate_domain = domain_id;
	fc_log(ctx, 't');
	return ctx->fail_invalidate_iotlb ? -EIO : 0;
}

static vtd_allowing_context_ops_t make_ops(void) {
	return (vtd_allowing_context_ops_t) {
		.runtime_ready = fc_ready,
		.read_context = fc_read,
		.write_context = fc_write,
		.blocked_context = fc_blocked,
		.writeback = fc_writeback,
		.invalidate_context = fc_invalidate_context,
		.invalidate_iotlb = fc_invalidate_iotlb,
	};
}

static bool rt_log_equals(const fake_context_t *ctx, const char *expected) {
	size_t length = 0;
	while(expected[length]) length++;
	return ctx->log_count == length
		&& memcmp(ctx->log, expected, length) == 0;
}

static void make_plan(vtd_activation_plan_t *plan, bool writeback) {
	memset(plan, 0, sizeof(*plan));
	plan->topology_generation = 7;
	plan->pci_generation = 1;
	plan->unit_count = 1;
	plan->requester_count = 1;
	plan->legacy_mode = true;
	plan->all_units_translation_disabled = true;
	plan->all_requesters_uniquely_owned = true;
	plan->rmrr_absent = true;
	plan->fault_handling_required = true;
	plan->invalidation_required = true;
	plan->units[0] = (vtd_unit_profile_t) {
		.selected_agaw_bits = 39,
		.second_level_levels = 3,
		.context_aw = 1,
		.physical_address_width_bits = 48,
		.domain_count = 256,
		.blocked_domain_id = 1,
		.table_writeback_required = writeback,
	};
	plan->tables[0] = (vtd_unit_table_plan_t) {
		.blocked_domain_id = 1,
		.selected_agaw_bits = 39,
		.second_level_levels = 3,
		.root_page_count = 1,
		.context_page_count = VTD_CONTEXT_TABLE_COUNT,
		.blocked_second_level_page_count = 1,
		.cover_all_requester_ids = true,
		.require_dma32_table_pages = true,
	};
	plan->requesters[0].requester_id = 0x20;
	plan->requesters[0].unit_index = 0;
	plan->requesters[0].function.generation = 1;
	plan->requesters[0].function.incarnation = 1;
}

static void init_fake(fake_context_t *ctx, uint64_t blocked_low,
		uint64_t blocked_high) {
	*ctx = (fake_context_t) {
		.ready = true,
		.current_low = blocked_low,
		.current_high = blocked_high,
		.blocked_low = blocked_low,
		.blocked_high = blocked_high,
	};
}

static bool runtime_context_rules_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, true);
	fake_context_t ctx;
	init_fake(&ctx, UINT64_C(0x9f001), (UINT64_C(1) << 8) | 1U);
	vtd_allowing_context_ops_t ops = make_ops();
	ops.private = &ctx;
	vtd_allowing_runtime_t runtime;
	vtd_allowing_backend_t backend;
	TEST_CHECK(vtd_allowing_runtime_backend_init(NULL, &plan, 0, &ops,
		&backend) == -EINVAL);
	TEST_CHECK(vtd_allowing_runtime_backend_init(&runtime, &plan, 1, &ops,
		&backend) == -EINVAL);
	vtd_allowing_context_ops_t missing = ops;
	missing.read_context = NULL;
	TEST_CHECK(vtd_allowing_runtime_backend_init(&runtime, &plan, 0,
		&missing, &backend) == -EINVAL);
	TEST_CHECK(vtd_allowing_runtime_backend_init(&runtime, &plan, 0, &ops,
		&backend) == 0);
	TEST_CHECK(backend.private == &runtime);
	uint64_t allow_low = UINT64_C(0x3f001);
	uint64_t allow_high = (UINT64_C(2) << 8) | 1U;

	ctx.ready = false;
	TEST_CHECK(backend.install_context(&runtime, 0, 0x20, 2,
		allow_low, allow_high) == -EPERM);
	TEST_CHECK(rt_log_equals(&ctx, "r"));
	ctx.log_count = 0;
	ctx.ready = true;
	ctx.current_low ^= UINT64_C(0x1000);
	TEST_CHECK(backend.install_context(&runtime, 0, 0x20, 2,
		allow_low, allow_high) == -EIO);
	TEST_CHECK(rt_log_equals(&ctx, "rBR"));
	TEST_CHECK(ctx.write_calls == 0);

	ctx.current_low = ctx.blocked_low;
	ctx.current_high = ctx.blocked_high;
	ctx.log_count = 0;
	TEST_CHECK(backend.install_context(&runtime, 0, 0x20, 0,
		allow_low, allow_high) == -EINVAL);
	TEST_CHECK(backend.install_context(&runtime, 0, 0x20, 2,
		allow_low & ~UINT64_C(1), allow_high) == -EINVAL);
	TEST_CHECK(backend.install_context(&runtime, 1, 0x20, 2,
		allow_low, allow_high) == -EINVAL);
	TEST_CHECK(ctx.write_calls == 0);
	ctx.log_count = 0;
	ctx.read_calls = 0;
	ctx.write_calls = 0;
	TEST_CHECK(backend.install_context(&runtime, 0, 0x20, 2,
		allow_low, allow_high) == 0);
	TEST_CHECK(rt_log_equals(&ctx, "rBRWR"));
	TEST_CHECK(ctx.current_low == allow_low
		&& ctx.current_high == allow_high);
	TEST_CHECK(ctx.write_calls == 1 && ctx.read_calls == 2);

	ctx.log_count = 0;
	TEST_CHECK(backend.block_context(&runtime, 0, 0x20, 3) == -EIO);
	TEST_CHECK(rt_log_equals(&ctx, "rR"));
	TEST_CHECK(ctx.write_calls == 1);
	ctx.log_count = 0;
	TEST_CHECK(backend.block_context(&runtime, 0, 0x20, 2) == 0);
	TEST_CHECK(rt_log_equals(&ctx, "rRBWR"));
	TEST_CHECK(ctx.current_low == ctx.blocked_low
		&& ctx.current_high == ctx.blocked_high);

	ctx.current_low = allow_low;
	ctx.current_high = allow_high;
	ctx.corrupt_write = true;
	ctx.log_count = 0;
	TEST_CHECK(backend.block_context(&runtime, 0, 0x20, 2) == -EIO);
	TEST_CHECK(ctx.current_low == (ctx.blocked_low ^ UINT64_C(0x1000)));
	ctx.corrupt_write = false;

	ctx.log_count = 0;
	TEST_CHECK(backend.invalidate_context(&runtime, 0) == 0);
	TEST_CHECK(backend.invalidate_iotlb(&runtime, 0, 2) == 0);
	TEST_CHECK(rt_log_equals(&ctx, "rcrt"));
	TEST_CHECK(ctx.last_invalidate_domain == 2);
	ctx.fail_invalidate_iotlb = 1;
	TEST_CHECK(backend.invalidate_iotlb(&runtime, 0, 2) == -EIO);
	ctx.fail_invalidate_iotlb = 0;

	_Alignas(4096) uint8_t table_pages[3][4096];
	vtd_sl_table_t table = {
		.page_count = 3,
	};
	for(unsigned i = 0; i < 3; ++i)
		table.pages[i].virtual_address = table_pages[i];
	ctx.log_count = 0;
	ctx.writeback_calls = 0;
	TEST_CHECK(backend.publish_table(&runtime, &table) == 0);
	TEST_CHECK(ctx.writeback_calls == 3);
	ctx.fail_writeback = 1;
	TEST_CHECK(backend.publish_table(&runtime, &table) == -EIO);
	ctx.fail_writeback = 0;
	make_plan(&plan, false);
	init_fake(&ctx, UINT64_C(0x9f001), (UINT64_C(1) << 8) | 1U);
	ops = make_ops();
	ops.private = &ctx;
	TEST_CHECK(vtd_allowing_runtime_backend_init(&runtime, &plan, 0, &ops,
		&backend) == 0);
	TEST_CHECK(backend.publish_table(&runtime, &table) == 0);
	TEST_CHECK(ctx.writeback_calls == 0);
	TEST_CHECK(backend.publish_table(&runtime, NULL) == -EINVAL);
	table.page_count = 0;
	TEST_CHECK(backend.publish_table(&runtime, &table) == -EINVAL);
	return true;
}

static bool runtime_domain_lifecycle_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, true);
	rt_reset_pages();
	fake_context_t ctx;
	init_fake(&ctx, UINT64_C(0x9f001), (UINT64_C(1) << 8) | 1U);
	vtd_allowing_context_ops_t ops = make_ops();
	ops.private = &ctx;
	vtd_allowing_runtime_t runtime;
	vtd_allowing_backend_t backend;
	TEST_CHECK(vtd_allowing_runtime_backend_init(&runtime, &plan, 0, &ops,
		&backend) == 0);
	vtd_allowing_domain_pool_t pool = {0};
	vtd_allowing_domain_t domain = {0};
	TEST_CHECK(vtd_allowing_domain_init(&domain, &pool, &plan, 0,
		RT_OWNER_GENERATION, &rt_allocator, &backend) == 0);
	TEST_CHECK(domain.domain_id == 2);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_ALLOWING);
	TEST_CHECK(ctx.current_low == domain.context_low
		&& ctx.current_high == domain.context_high);
	TEST_CHECK(ctx.write_calls == 1);
	TEST_CHECK(ctx.writeback_calls > 0);
	TEST_CHECK(ctx.invalidate_context_calls == 1
		&& ctx.invalidate_iotlb_calls == 1);
	TEST_CHECK(vtd_allowing_domain_block(&domain,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(ctx.current_low == ctx.blocked_low
		&& ctx.current_high == ctx.blocked_high);
	TEST_CHECK(ctx.write_calls == 2);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x20,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_unmap(&domain, 0,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(rt_live_pages == 0);
	return true;
}

static bool runtime_domain_cleanup_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, true);
	rt_reset_pages();
	fake_context_t ctx;
	init_fake(&ctx, UINT64_C(0x9f001), (UINT64_C(1) << 8) | 1U);
	vtd_allowing_context_ops_t ops = make_ops();
	ops.private = &ctx;
	vtd_allowing_runtime_t runtime;
	vtd_allowing_backend_t backend;
	TEST_CHECK(vtd_allowing_runtime_backend_init(&runtime, &plan, 0, &ops,
		&backend) == 0);
	vtd_allowing_domain_pool_t pool = {0};
	vtd_allowing_domain_t domain = {0};
	TEST_CHECK(vtd_allowing_domain_init(&domain, &pool, &plan, 0,
		RT_OWNER_GENERATION, &rt_allocator, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		RT_OWNER_GENERATION) == 0);
	ctx.corrupt_write = true;
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		RT_OWNER_GENERATION) == -EIO);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_ATTACHED);
	TEST_CHECK(ctx.current_low == ctx.blocked_low
		&& ctx.current_high == ctx.blocked_high);
	vtd_allowing_domain_receipt_t receipt;
	TEST_CHECK(vtd_allowing_domain_receipt_read(&domain, &receipt) == 0);
	TEST_CHECK(receipt.requester_attempted_mask == 1
		&& receipt.requester_blocked_mask == 1
		&& !receipt.cleanup_failed);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x20,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_unmap(&domain, 0,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		RT_OWNER_GENERATION) == 0);
	TEST_CHECK(rt_live_pages == 0);
	return true;
}

bool vtd_allowing_runtime_test(void) {
	return runtime_context_rules_test()
		&& runtime_domain_lifecycle_test()
		&& runtime_domain_cleanup_test();
}
