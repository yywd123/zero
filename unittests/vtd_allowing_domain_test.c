#include <kernel/vtd_allowing_domain.h>

#include <utils/memutils.h>

#include "test.h"

#define TEST_PAGE_BASE UINT64_C(0x200000)
#define TEST_PAGE_COUNT 64U
#define TEST_PAGE_SIZE 4096U
#define TEST_OWNER_GENERATION UINT64_C(0x11)

static _Alignas(4096) uint8_t test_pages[TEST_PAGE_COUNT][TEST_PAGE_SIZE];
static unsigned test_next_page;
static int test_live_pages;

static void reset_test_pages(void) {
	test_next_page = 0;
	test_live_pages = 0;
}

static int test_allocate(void *private, uintptr_t *out_physical,
		void **out_virtual) {
	(void)private;
	if(test_next_page >= TEST_PAGE_COUNT) return -ENOMEM;
	unsigned page = test_next_page++;
	*out_physical = TEST_PAGE_BASE + (uintptr_t)page * TEST_PAGE_SIZE;
	*out_virtual = test_pages[page];
	test_live_pages++;
	return 0;
}

static void test_free(void *private, uintptr_t physical,
		void *virtual_address) {
	(void)private;
	(void)virtual_address;
	if(physical < TEST_PAGE_BASE
			|| ((physical - TEST_PAGE_BASE) % TEST_PAGE_SIZE) != 0
			|| ((physical - TEST_PAGE_BASE) / TEST_PAGE_SIZE)
				>= TEST_PAGE_COUNT)
		return;
	test_live_pages--;
}

static vtd_table_page_allocator_t test_allocator = {
	.allocate = test_allocate,
	.free = test_free,
};

static void make_plan(vtd_activation_plan_t *plan, bool writeback,
		unsigned requester_count) {
	memset(plan, 0, sizeof(*plan));
	plan->topology_generation = 7;
	plan->pci_generation = 1;
	plan->unit_count = 1;
	plan->requester_count = (uint16_t)requester_count;
	plan->legacy_mode = true;
	plan->all_units_translation_disabled = true;
	plan->all_requesters_uniquely_owned = true;
	plan->rmrr_absent = true;
	plan->fault_handling_required = true;
	plan->invalidation_required = true;
	plan->units[0] = (vtd_unit_profile_t) {
		.segment = 0,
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
	for(unsigned i = 0; i < requester_count; ++i) {
		plan->requesters[i].requester_id = (uint16_t)(0x20 + i);
		plan->requesters[i].unit_index = 0;
		plan->requesters[i].function.generation = 1;
		plan->requesters[i].function.incarnation = 1;
	}
}

static void make_deferred_plan(vtd_activation_plan_t *plan,
		bool writeback) {
	make_plan(plan, writeback, 0);
	plan->pci_generation = 0;
	plan->all_requesters_uniquely_owned = false;
	plan->requester_audit_deferred = true;
}

static vtd_requester_audit_t make_audit(const vtd_activation_plan_t *plan,
		uint8_t unit, uint16_t requester_id) {
	uint8_t devfn = (uint8_t)requester_id;
	return (vtd_requester_audit_t) {
		.topology_generation = plan->topology_generation,
		.function = {
			.location = {
				.segment = plan->units[unit].segment,
				.bus = (uint8_t)(requester_id >> 8),
				.device = (uint8_t)(devfn >> 3),
				.function = (uint8_t)(devfn & 0x7U),
			},
			.generation = 1,
			.incarnation = 1,
		},
		.requester_id = requester_id,
		.unit_index = unit,
		.explicit_scope = true,
		.direct_root_endpoint = true,
	};
}

typedef struct test_backend {
	char log[96];
	unsigned log_count;
	unsigned publish_calls;
	unsigned install_calls;
	unsigned block_calls;
	unsigned context_invalidations;
	unsigned iotlb_invalidations;
	int fail_publish;
	int fail_install;
	int fail_block;
	int fail_context_invalidation;
	int fail_iotlb_invalidation;
	uint64_t last_low;
	uint64_t last_high;
	uint16_t last_domain;
	uint16_t last_install_requester;
	uint16_t last_block_requester;
	uint16_t last_block_domain;
} test_backend_t;

static void log_event(test_backend_t *backend, char event) {
	if(backend->log_count < sizeof(backend->log))
		backend->log[backend->log_count++] = event;
}

static int test_publish_table(void *private, const vtd_sl_table_t *table) {
	test_backend_t *backend = private;
	backend->publish_calls++;
	log_event(backend, 'p');
	if(backend->fail_publish == (int)backend->publish_calls)
		return -EIO;
	return table ? 0 : -EINVAL;
}

static int test_install_context(void *private, size_t unit,
		uint16_t requester_id, uint16_t domain_id,
		uint64_t low, uint64_t high) {
	test_backend_t *backend = private;
	(void)unit;
	backend->install_calls++;
	backend->last_install_requester = requester_id;
	backend->last_domain = domain_id;
	log_event(backend, 'i');
	backend->last_low = low;
	backend->last_high = high;
	if(backend->fail_install == (int)backend->install_calls)
		return -EIO;
	return 0;
}

static int test_block_context(void *private, size_t unit,
		uint16_t requester_id, uint16_t domain_id) {
	test_backend_t *backend = private;
	(void)unit;
	backend->block_calls++;
	backend->last_block_requester = requester_id;
	backend->last_block_domain = domain_id;
	log_event(backend, 'b');
	if(backend->fail_block == (int)backend->block_calls)
		return -EIO;
	return 0;
}

static int test_invalidate_context(void *private, size_t unit) {
	test_backend_t *backend = private;
	(void)unit;
	backend->context_invalidations++;
	log_event(backend, 'c');
	if(backend->fail_context_invalidation
			== (int)backend->context_invalidations)
		return -EIO;
	return 0;
}

static int test_invalidate_iotlb(void *private, size_t unit,
		uint16_t domain_id) {
	test_backend_t *backend = private;
	(void)unit;
	backend->iotlb_invalidations++;
	backend->last_domain = domain_id;
	log_event(backend, 't');
	if(backend->fail_iotlb_invalidation
			== (int)backend->iotlb_invalidations)
		return -EIO;
	return 0;
}

static vtd_allowing_backend_t make_backend(test_backend_t *backend,
		bool with_publish) {
	*backend = (test_backend_t) {0};
	return (vtd_allowing_backend_t) {
		.publish_table = with_publish ? test_publish_table : NULL,
		.install_context = test_install_context,
		.block_context = test_block_context,
		.invalidate_context = test_invalidate_context,
		.invalidate_iotlb = test_invalidate_iotlb,
		.private = backend,
	};
}

static bool log_equals(const test_backend_t *backend, const char *expected) {
	size_t length = 0;
	while(expected[length]) length++;
	return backend->log_count == length
		&& memcmp(backend->log, expected, length) == 0;
}

static int init_domain(vtd_allowing_domain_t *domain,
		vtd_allowing_domain_pool_t *pool,
		const vtd_activation_plan_t *plan,
		const vtd_allowing_backend_t *backend) {
	*domain = (vtd_allowing_domain_t) {0};
	return vtd_allowing_domain_init(domain, pool, plan, 0,
		TEST_OWNER_GENERATION, &test_allocator, backend);
}

static bool domain_lifecycle_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, true, 1);
	reset_test_pages();
	vtd_allowing_domain_pool_t pool = {0};
	test_backend_t backend_state;
	vtd_allowing_backend_t backend = make_backend(&backend_state, true);
	vtd_allowing_domain_t domain;
	TEST_CHECK(init_domain(&domain, &pool, &plan, &backend) == 0);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_CREATED);
	TEST_CHECK(domain.domain_id == 2);
	uintptr_t root = vtd_sl_table_root_physical(&domain.table);
	TEST_CHECK(root == TEST_PAGE_BASE);
	TEST_CHECK(domain.context_low == ((uint64_t)root | UINT64_C(1)));
	TEST_CHECK(domain.context_high == ((UINT64_C(2) << 8) | UINT64_C(1)));

	const uintptr_t mapped_a = UINT64_C(0x30000000);
	const uintptr_t mapped_b = UINT64_C(0x30001000);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0, mapped_a,
		DMA_IOVA_DIR_TO_DEVICE, TEST_OWNER_GENERATION + 1U)
		== -EKEYREVOKED);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0, mapped_a,
		DMA_IOVA_DIR_TO_DEVICE, TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&domain, UINT64_C(0x1000),
		mapped_b, DMA_IOVA_DIR_FROM_DEVICE, TEST_OWNER_GENERATION)
		== 0);
	TEST_CHECK(domain.table.mapping_count == 2);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION + 1U) == -EKEYREVOKED);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x99, NULL,
		TEST_OWNER_GENERATION) == -ENODEV);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_state(&domain)
		== VTD_ALLOWING_DOMAIN_ATTACHED);
	TEST_CHECK(vtd_allowing_domain_requester_count(&domain) == 1);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == -EEXIST);

	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION + 1U) == -EKEYREVOKED);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_state(&domain)
		== VTD_ALLOWING_DOMAIN_ALLOWING);
	TEST_CHECK(log_equals(&backend_state, "pict"));
	TEST_CHECK(backend_state.install_calls == 1);
	TEST_CHECK(backend_state.context_invalidations == 1);
	TEST_CHECK(backend_state.iotlb_invalidations == 1);
	TEST_CHECK(backend_state.last_low == domain.context_low);
	TEST_CHECK(backend_state.last_high == domain.context_high);
	TEST_CHECK(backend_state.last_domain == 2);
	vtd_allowing_domain_receipt_t receipt;
	TEST_CHECK(vtd_allowing_domain_receipt_read(&domain, &receipt) == 0);
	TEST_CHECK(receipt.publish_done && receipt.context_invalidated
		&& receipt.iotlb_invalidated && !receipt.cleanup_failed);
	TEST_CHECK(receipt.requester_attempted_mask == 1
		&& receipt.requester_installed_mask == 1);

	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == -EALREADY);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == -EPERM);
	TEST_CHECK(vtd_allowing_domain_map(&domain, UINT64_C(0x2000),
		mapped_a, DMA_IOVA_DIR_TO_DEVICE, TEST_OWNER_GENERATION)
		== -EPERM);
	TEST_CHECK(vtd_allowing_domain_unmap(&domain, 0,
		TEST_OWNER_GENERATION) == -EPERM);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x20,
		TEST_OWNER_GENERATION) == -EPERM);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == -EBUSY);

	TEST_CHECK(vtd_allowing_domain_block(&domain,
		TEST_OWNER_GENERATION + 1U) == -EKEYREVOKED);
	TEST_CHECK(vtd_allowing_domain_block(&domain,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_state(&domain)
		== VTD_ALLOWING_DOMAIN_BLOCKED);
	TEST_CHECK(log_equals(&backend_state, "pictbct"));
	TEST_CHECK(backend_state.block_calls == 1);
	TEST_CHECK(backend_state.last_block_domain == 2);
	TEST_CHECK(vtd_allowing_domain_block(&domain,
		TEST_OWNER_GENERATION) == -EPERM);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == -EPERM);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == -EPERM);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == -EBUSY);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x20,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_state(&domain)
		== VTD_ALLOWING_DOMAIN_BLOCKED);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x20,
		TEST_OWNER_GENERATION) == -ENOENT);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == -EBUSY);
	TEST_CHECK(vtd_allowing_domain_unmap(&domain, UINT64_C(0x1000),
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_unmap(&domain, 0,
		TEST_OWNER_GENERATION + 1U) == -EKEYREVOKED);
	TEST_CHECK(vtd_allowing_domain_unmap(&domain, 0,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION + 1U) == -EKEYREVOKED);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_state(&domain)
		== VTD_ALLOWING_DOMAIN_RELEASED);
	TEST_CHECK(test_live_pages == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == -EPERM);
	return true;
}

static bool domain_pool_and_reinit_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, true, 1);
	reset_test_pages();
	vtd_allowing_domain_pool_t pool = {0};
	test_backend_t backend_state;
	vtd_allowing_backend_t backend = make_backend(&backend_state, true);
	vtd_allowing_domain_t first;
	vtd_allowing_domain_t second;
	TEST_CHECK(init_domain(&first, &pool, &plan, &backend) == 0);
	TEST_CHECK(first.domain_id == 2);
	TEST_CHECK(init_domain(&second, &pool, &plan, &backend) == 0);
	TEST_CHECK(second.domain_id == 3);
	int pages_before = test_live_pages;
	vtd_allowing_domain_t copy = first;
	TEST_CHECK(vtd_allowing_domain_init(&copy, &pool, &plan, 0,
		TEST_OWNER_GENERATION, &test_allocator, &backend) == -EBUSY);
	TEST_CHECK(test_live_pages == pages_before);
	TEST_CHECK(copy.state == VTD_ALLOWING_DOMAIN_CREATED);

	TEST_CHECK(vtd_allowing_domain_map(&first, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&second, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&second, 0x20, NULL,
		TEST_OWNER_GENERATION) == -EBUSY);
	TEST_CHECK(vtd_allowing_domain_detach(&first, 0x20,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&second, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);

	TEST_CHECK(vtd_allowing_domain_unmap(&first, 0,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&first,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_init(&first, &pool, &plan, 0,
		TEST_OWNER_GENERATION, &test_allocator, &backend) == 0);
	TEST_CHECK(first.domain_id == 4);
	TEST_CHECK(first.context_high
		== ((UINT64_C(4) << 8) | UINT64_C(1)));
	TEST_CHECK(vtd_allowing_domain_allow(&first,
		TEST_OWNER_GENERATION) == -EPERM);

	TEST_CHECK(vtd_allowing_domain_allow(&second,
		TEST_OWNER_GENERATION) == 0);
	pages_before = test_live_pages;
	TEST_CHECK(vtd_allowing_domain_init(&second, &pool, &plan, 0,
		TEST_OWNER_GENERATION, &test_allocator, &backend) == -EBUSY);
	TEST_CHECK(second.state == VTD_ALLOWING_DOMAIN_ALLOWING);
	TEST_CHECK(test_live_pages == pages_before);

	vtd_allowing_domain_pool_t exhausted = {0};
	exhausted.next_domain_id[0] = 256;
	pages_before = test_live_pages;
	vtd_allowing_domain_t rejected;
	TEST_CHECK(init_domain(&rejected, &exhausted, &plan, &backend)
		== -ENOSPC);
	TEST_CHECK(test_live_pages == pages_before);

	vtd_activation_plan_t bad_plan = plan;
	bad_plan.legacy_mode = false;
	TEST_CHECK(init_domain(&rejected, &pool, &bad_plan, &backend)
		== -EINVAL);
	bad_plan = plan;
	bad_plan.topology_generation = 0;
	TEST_CHECK(init_domain(&rejected, &pool, &bad_plan, &backend)
		== -EINVAL);
	TEST_CHECK(test_live_pages == pages_before);
	return true;
}

static bool domain_attach_ordering_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, false, 1);
	reset_test_pages();
	vtd_allowing_domain_pool_t pool = {0};
	test_backend_t backend_state;
	vtd_allowing_backend_t backend = make_backend(&backend_state, false);
	vtd_allowing_domain_t domain;
	TEST_CHECK(init_domain(&domain, &pool, &plan, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == -EPERM);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == -EINVAL);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_ATTACHED);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x20,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_CREATED);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(test_live_pages == 0);
	return true;
}

static bool domain_multi_requester_test(void) {
	vtd_activation_plan_t plan;
	make_plan(&plan, true, 2);
	reset_test_pages();
	vtd_allowing_domain_pool_t pool = {0};
	test_backend_t backend_state;
	vtd_allowing_backend_t backend = make_backend(&backend_state, true);
	vtd_allowing_domain_t domain;
	TEST_CHECK(init_domain(&domain, &pool, &plan, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x21, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_requester_count(&domain) == 2);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(log_equals(&backend_state, "piict"));
	TEST_CHECK(backend_state.install_calls == 2);
	TEST_CHECK(vtd_allowing_domain_block(&domain,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(log_equals(&backend_state, "piictbbct"));
	TEST_CHECK(backend_state.block_calls == 2);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x20,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x21,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_BLOCKED);
	TEST_CHECK(vtd_allowing_domain_unmap(&domain, 0,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(test_live_pages == 0);
	return true;
}

static bool domain_allow_cleanup_test(void) {
	vtd_activation_plan_t plan;
	vtd_allowing_domain_pool_t pool = {0};
	test_backend_t state;
	vtd_allowing_backend_t backend;
	vtd_allowing_domain_t domain;
	vtd_allowing_domain_receipt_t receipt;

	make_plan(&plan, true, 2);
	reset_test_pages();
	backend = make_backend(&state, true);
	state.fail_install = 2;
	TEST_CHECK(init_domain(&domain, &pool, &plan, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x21, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == -EIO);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_ATTACHED);
	TEST_CHECK(log_equals(&state, "piibbct"));
	TEST_CHECK(vtd_allowing_domain_receipt_read(&domain, &receipt) == 0);
	TEST_CHECK(receipt.first_error == -EIO
		&& receipt.failed_step == VTD_ALLOWING_STEP_INSTALL_CONTEXT);
	TEST_CHECK(receipt.requester_attempted_mask == 3
		&& receipt.requester_installed_mask == 1);
	TEST_CHECK(receipt.requester_blocked_mask == 3
		&& receipt.requester_cleanup_failed_mask == 0);
	TEST_CHECK(receipt.context_invalidated && receipt.iotlb_invalidated
		&& !receipt.cleanup_failed);
	TEST_CHECK(domain.table.mapping_count == 1);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x20,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_detach(&domain, 0x21,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_unmap(&domain, 0,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == 0);

	make_plan(&plan, true, 2);
	reset_test_pages();
	pool = (vtd_allowing_domain_pool_t) {0};
	backend = make_backend(&state, true);
	state.fail_install = 2;
	state.fail_block = 1;
	TEST_CHECK(init_domain(&domain, &pool, &plan, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x21, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == -EIO);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_QUARANTINED);
	TEST_CHECK(log_equals(&state, "piibbct"));
	TEST_CHECK(vtd_allowing_domain_receipt_read(&domain, &receipt) == 0);
	TEST_CHECK(receipt.cleanup_failed
		&& receipt.cleanup_error == -EIO
		&& receipt.requester_cleanup_failed_mask == 1
		&& receipt.requester_blocked_mask == 2);
	TEST_CHECK(receipt.context_invalidated && receipt.iotlb_invalidated);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == -EBUSY);

	make_plan(&plan, true, 1);
	reset_test_pages();
	pool = (vtd_allowing_domain_pool_t) {0};
	backend = make_backend(&state, true);
	state.fail_publish = 1;
	TEST_CHECK(init_domain(&domain, &pool, &plan, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&domain, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_allow(&domain,
		TEST_OWNER_GENERATION) == -EIO);
	TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_QUARANTINED);
	TEST_CHECK(log_equals(&state, "p"));
	TEST_CHECK(state.install_calls == 0
		&& state.context_invalidations == 0
		&& state.iotlb_invalidations == 0);
	TEST_CHECK(vtd_allowing_domain_receipt_read(&domain, &receipt) == 0);
	TEST_CHECK(receipt.failed_step == VTD_ALLOWING_STEP_PUBLISH_TABLE
		&& receipt.first_error == -EIO && !receipt.publish_done);
	TEST_CHECK(vtd_allowing_domain_destroy(&domain,
		TEST_OWNER_GENERATION) == -EBUSY);
	return true;
}

static bool domain_block_failure_test(void) {
	vtd_activation_plan_t plan;
	test_backend_t state;
	vtd_allowing_backend_t backend;
	vtd_allowing_domain_t domain;
	vtd_allowing_domain_receipt_t receipt;

	for(int failure = 0; failure < 4; ++failure) {
		make_plan(&plan, true, 2);
		reset_test_pages();
		vtd_allowing_domain_pool_t pool = {0};
		backend = make_backend(&state, true);
		TEST_CHECK(init_domain(&domain, &pool, &plan, &backend) == 0);
		TEST_CHECK(vtd_allowing_domain_map(&domain, 0,
			UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
			TEST_OWNER_GENERATION) == 0);
		TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x20, NULL,
			TEST_OWNER_GENERATION) == 0);
		TEST_CHECK(vtd_allowing_domain_attach(&domain, 0x21, NULL,
			TEST_OWNER_GENERATION) == 0);
		TEST_CHECK(vtd_allowing_domain_allow(&domain,
			TEST_OWNER_GENERATION) == 0);
		if(failure == 0) state.fail_block = 1;
		if(failure == 1) state.fail_block = 2;
		if(failure == 2) state.fail_context_invalidation = 2;
		if(failure == 3) state.fail_iotlb_invalidation = 2;
		TEST_CHECK(vtd_allowing_domain_block(&domain,
			TEST_OWNER_GENERATION) == -EIO);
		TEST_CHECK(domain.state == VTD_ALLOWING_DOMAIN_QUARANTINED);
		TEST_CHECK(vtd_allowing_domain_receipt_read(&domain, &receipt)
			== 0);
		TEST_CHECK(receipt.requester_block_attempted_mask == 3);
		if(failure == 0) {
			TEST_CHECK(receipt.requester_blocked_mask == 2);
			TEST_CHECK(receipt.failed_step
				== VTD_ALLOWING_STEP_BLOCK_CONTEXT);
			TEST_CHECK(receipt.context_invalidated
				&& receipt.iotlb_invalidated);
			TEST_CHECK(state.block_calls == 2);
		} else if(failure == 1) {
			TEST_CHECK(receipt.requester_blocked_mask == 1);
			TEST_CHECK(receipt.failed_step
				== VTD_ALLOWING_STEP_BLOCK_CONTEXT);
			TEST_CHECK(receipt.context_invalidated
				&& receipt.iotlb_invalidated);
			TEST_CHECK(state.block_calls == 2);
		} else if(failure == 2) {
			TEST_CHECK(receipt.requester_blocked_mask == 3);
			TEST_CHECK(receipt.failed_step
				== VTD_ALLOWING_STEP_INVALIDATE_CONTEXT);
			TEST_CHECK(!receipt.context_invalidated
				&& receipt.iotlb_invalidated);
		} else {
			TEST_CHECK(receipt.requester_blocked_mask == 3);
			TEST_CHECK(receipt.failed_step
				== VTD_ALLOWING_STEP_INVALIDATE_IOTLB);
			TEST_CHECK(receipt.context_invalidated
				&& !receipt.iotlb_invalidated);
		}
		TEST_CHECK(vtd_allowing_domain_requester_count(&domain) == 2);
		TEST_CHECK(domain.table.mapping_count == 1);
		TEST_CHECK(vtd_allowing_domain_destroy(&domain,
			TEST_OWNER_GENERATION) == -EBUSY);
	}
	return true;
}

static bool domain_deferred_audit_test(void) {
	vtd_activation_plan_t plan;
	make_deferred_plan(&plan, true);
	reset_test_pages();
	vtd_allowing_domain_pool_t pool = {0};
	test_backend_t state;
	vtd_allowing_backend_t backend = make_backend(&state, true);
	vtd_allowing_domain_t first;
	vtd_allowing_domain_t second;
	TEST_CHECK(init_domain(&first, &pool, &plan, &backend) == 0);
	TEST_CHECK(init_domain(&second, &pool, &plan, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&first, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&second, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	vtd_requester_audit_t audit = make_audit(&plan, 0, 0x20);
	vtd_requester_audit_t bad = audit;
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, NULL,
		TEST_OWNER_GENERATION) == -EINVAL);
	bad.topology_generation++;
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &bad,
		TEST_OWNER_GENERATION) == -ESTALE);
	bad = audit;
	bad.unit_index = 1;
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &bad,
		TEST_OWNER_GENERATION) == -ENODEV);
	bad = audit;
	bad.requester_id = 0x21;
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &bad,
		TEST_OWNER_GENERATION) == -EINVAL);
	bad = audit;
	bad.function.location.segment = 1;
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &bad,
		TEST_OWNER_GENERATION) == -ENODEV);
	bad = audit;
	bad.function.location.bus = 1;
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &bad,
		TEST_OWNER_GENERATION) == -EINVAL);
	bad = audit;
	bad.function.location.device = 5;
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &bad,
		TEST_OWNER_GENERATION) == -EINVAL);
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &audit,
		TEST_OWNER_GENERATION + 1U) == -EKEYREVOKED);
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &audit,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &audit,
		TEST_OWNER_GENERATION) == -EEXIST);
	TEST_CHECK(vtd_allowing_domain_attach(&second, 0x20, &audit,
		TEST_OWNER_GENERATION) == -EBUSY);
	TEST_CHECK(vtd_allowing_domain_detach(&first, 0x20,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_attach(&second, 0x20, &audit,
		TEST_OWNER_GENERATION) == 0);
	vtd_requester_audit_t audit21 = make_audit(&plan, 0, 0x21);
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x21, &audit21,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_requester_count(&first) == 1);
	TEST_CHECK(vtd_allowing_domain_detach(&first, 0x21,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_detach(&second, 0x20,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_unmap(&first, 0,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_unmap(&second, 0,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&first,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&second,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(test_live_pages == 0);

	/* deferred plan 与静态 requester 列表不能混用。 */
	vtd_activation_plan_t inconsistent;
	make_deferred_plan(&inconsistent, true);
	inconsistent.requester_count = 1;
	vtd_allowing_domain_pool_t rejected_pool = {0};
	vtd_allowing_domain_t rejected;
	TEST_CHECK(init_domain(&rejected, &rejected_pool, &inconsistent,
		&backend) == -EINVAL);

	/* non-deferred plan 仍按 plan 列表校验，不接受额外 audit。 */
	make_plan(&plan, true, 1);
	reset_test_pages();
	pool = (vtd_allowing_domain_pool_t) {0};
	backend = make_backend(&state, true);
	TEST_CHECK(init_domain(&first, &pool, &plan, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&first, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	audit = make_audit(&plan, 0, 0x20);
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &audit,
		TEST_OWNER_GENERATION) == -EINVAL);
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, NULL,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_detach(&first, 0x20,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_unmap(&first, 0,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&first,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(test_live_pages == 0);

	/* per-unit requester owner 槽耗尽时 fail closed。 */
	make_deferred_plan(&plan, true);
	reset_test_pages();
	pool = (vtd_allowing_domain_pool_t) {0};
	for(unsigned i = 0; i < VTD_ALLOWING_DOMAIN_POOL_REQUESTERS; ++i)
		pool.requester_owner[0][i] =
			(vtd_allowing_requester_owner_t) {
				.requester_id = (uint16_t)(0x100U + i),
				.domain_id = 99,
			};
	backend = make_backend(&state, true);
	TEST_CHECK(init_domain(&first, &pool, &plan, &backend) == 0);
	TEST_CHECK(vtd_allowing_domain_map(&first, 0,
		UINT64_C(0x30000000), DMA_IOVA_DIR_TO_DEVICE,
		TEST_OWNER_GENERATION) == 0);
	audit = make_audit(&plan, 0, 0x20);
	TEST_CHECK(vtd_allowing_domain_attach(&first, 0x20, &audit,
		TEST_OWNER_GENERATION) == -ENOSPC);
	TEST_CHECK(vtd_allowing_domain_requester_count(&first) == 0);
	TEST_CHECK(vtd_allowing_domain_state(&first)
		== VTD_ALLOWING_DOMAIN_CREATED);
	TEST_CHECK(vtd_allowing_domain_unmap(&first, 0,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(vtd_allowing_domain_destroy(&first,
		TEST_OWNER_GENERATION) == 0);
	TEST_CHECK(test_live_pages == 0);
	return true;
}

bool vtd_allowing_domain_test(void) {
	return domain_lifecycle_test()
		&& domain_pool_and_reinit_test()
		&& domain_attach_ordering_test()
		&& domain_multi_requester_test()
		&& domain_allow_cleanup_test()
		&& domain_block_failure_test()
		&& domain_deferred_audit_test();
}
