#include "test.h"

#include <kernel/device_irq_route_msix.h>
#include <kernel/dma_domain.h>
#include <kernel/dma_object.h>
#include <kernel/dma_revoke.h>

#define XHCI_CORE_ROLE_COUNT 10U
#define XHCI_SCRATCHPAD_MAX 16U
#define XHCI_PROFILE_MAX_ROLES (XHCI_CORE_ROLE_COUNT + 1U + XHCI_SCRATCHPAD_MAX)
#define XHCI_IOVA_LIMIT UINT64_C(0x100000000)
#define XHCI_IOVA_BASE UINT64_C(0x100000)
#define XHCI_OWNER_GENERATION UINT64_C(0x11)

typedef struct xhci_profile_role {
	const char *name;
	dma_iova_direction_t direction;
} xhci_profile_role_t;

/* 与 doc/roadmap/xhci-hid-profile.md 的核心角色表保持一致。 */
static const xhci_profile_role_t core_roles[XHCI_CORE_ROLE_COUNT] = {
	{ "command ring", DMA_IOVA_DIR_TO_DEVICE },
	{ "event ring", DMA_IOVA_DIR_FROM_DEVICE },
	{ "ERST", DMA_IOVA_DIR_TO_DEVICE },
	{ "DCBAA", DMA_IOVA_DIR_TO_DEVICE },
	{ "input context", DMA_IOVA_DIR_TO_DEVICE },
	{ "output context", DMA_IOVA_DIR_BIDIRECTIONAL },
	{ "EP0 transfer ring", DMA_IOVA_DIR_TO_DEVICE },
	{ "EP0 data", DMA_IOVA_DIR_FROM_DEVICE },
	{ "EP1 IN transfer ring", DMA_IOVA_DIR_TO_DEVICE },
	{ "EP1 report", DMA_IOVA_DIR_FROM_DEVICE },
};

typedef struct profile_context {
	uint32_t pins;
	uint32_t unpins;
	uint32_t page_pins[32];
	int fail_pin_page;
} profile_context_t;

static int profile_pin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)direction;
	profile_context_t *ctx = context;
	if((int)page_index == ctx->fail_pin_page) return -ENOMEM;
	if(page_index >= 32U) return -EINVAL;
	ctx->page_pins[page_index]++;
	ctx->pins++;
	return 0;
}

static void profile_unpin(void *context, uint64_t page_index,
		dma_iova_direction_t direction) {
	(void)direction;
	profile_context_t *ctx = context;
	if(page_index < 32U && ctx->page_pins[page_index] > 0) {
		ctx->page_pins[page_index]--;
		if(ctx->pins > 0) ctx->pins--;
		ctx->unpins++;
	}
}

static const dma_object_backend_t profile_object_backend = {
	.pin_page = profile_pin,
	.unpin_page = profile_unpin,
};

static unsigned profile_role_count(unsigned scratchpad_count) {
	if(scratchpad_count > XHCI_SCRATCHPAD_MAX) return 0;
	return XHCI_CORE_ROLE_COUNT + (scratchpad_count ? 1U + scratchpad_count : 0U);
}

static unsigned build_profile_roles(unsigned scratchpad_count,
		xhci_profile_role_t *roles) {
	if(scratchpad_count > XHCI_SCRATCHPAD_MAX) return 0;
	for(unsigned i = 0; i < XHCI_CORE_ROLE_COUNT; ++i)
		roles[i] = core_roles[i];
	unsigned count = XHCI_CORE_ROLE_COUNT;
	if(scratchpad_count == 0) return count;
	roles[count++] = (xhci_profile_role_t) {
		"scratchpad pointer array", DMA_IOVA_DIR_TO_DEVICE,
	};
	for(unsigned i = 0; i < scratchpad_count; ++i)
		roles[count++] = (xhci_profile_role_t) {
			"scratchpad page", DMA_IOVA_DIR_BIDIRECTIONAL,
		};
	return count;
}

static bool profile_scratchpad_roles_test(unsigned scratchpad_count) {
	xhci_profile_role_t roles[XHCI_PROFILE_MAX_ROLES];
	unsigned role_count = build_profile_roles(scratchpad_count, roles);
	TEST_CHECK(role_count == profile_role_count(scratchpad_count));
	TEST_CHECK(role_count > XHCI_CORE_ROLE_COUNT);
	TEST_CHECK(roles[XHCI_CORE_ROLE_COUNT].direction
		== DMA_IOVA_DIR_TO_DEVICE);
	for(unsigned i = 0; i < scratchpad_count; ++i)
		TEST_CHECK(roles[XHCI_CORE_ROLE_COUNT + 1U + i].direction
			== DMA_IOVA_DIR_BIDIRECTIONAL);

	profile_context_t ctx = { .fail_pin_page = -1 };
	dma_domain_t domain;
	dma_object_t objects[XHCI_PROFILE_MAX_ROLES];
	uint64_t iovas[XHCI_PROFILE_MAX_ROLES];
	TEST_CHECK(dma_domain_init(&domain, XHCI_IOVA_BASE, XHCI_IOVA_LIMIT,
		XHCI_OWNER_GENERATION) == 0);
	TEST_CHECK(dma_domain_attach(&domain, 0x20,
		XHCI_OWNER_GENERATION) == 0);
	for(unsigned i = 0; i < role_count; ++i) {
		TEST_CHECK(dma_domain_map(&domain, DMA_IOVA_PAGE_SIZE, 0,
			roles[i].direction, &iovas[i]) == 0);
		TEST_CHECK((iovas[i] & (DMA_IOVA_PAGE_SIZE - 1U)) == 0);
		TEST_CHECK(iovas[i] >= XHCI_IOVA_BASE
			&& iovas[i] + DMA_IOVA_PAGE_SIZE <= XHCI_IOVA_LIMIT);
		TEST_CHECK(dma_domain_contains(&domain, iovas[i],
			DMA_IOVA_PAGE_SIZE, roles[i].direction));
		TEST_CHECK(dma_object_create(&objects[i],
			&profile_object_backend, &ctx, i + 1U,
			XHCI_OWNER_GENERATION,
			(uint64_t)i * DMA_IOVA_PAGE_SIZE, DMA_IOVA_PAGE_SIZE,
			roles[i].direction) == 0);
	}
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == role_count);
	for(unsigned i = 0; i < role_count; ++i)
		for(unsigned j = i + 1U; j < role_count; ++j) {
			uint64_t end = iovas[i] + DMA_IOVA_PAGE_SIZE;
			TEST_CHECK(end <= iovas[j]
				|| iovas[j] + DMA_IOVA_PAGE_SIZE <= iovas[i]);
		}
	TEST_CHECK(ctx.pins == role_count && ctx.unpins == 0);
	TEST_CHECK(dma_domain_allow(&domain) == 0);
	TEST_CHECK(dma_domain_block(&domain) == 0);
	for(unsigned i = role_count; i > 0; --i) {
		unsigned index = i - 1U;
		TEST_CHECK(dma_domain_unmap(&domain, iovas[index],
			DMA_IOVA_PAGE_SIZE) == 0);
		TEST_CHECK(dma_object_release(&objects[index]) == 0);
		TEST_CHECK(dma_object_state(&objects[index])
			== DMA_OBJECT_RELEASED);
	}
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 0);
	TEST_CHECK(ctx.pins == 0 && ctx.unpins == role_count);
	TEST_CHECK(dma_domain_detach(&domain, 0x20,
		XHCI_OWNER_GENERATION) == 0);
	return true;
}

static bool profile_partial_setup_failure_test(void) {
	for(unsigned failure_role = 0;
			failure_role < XHCI_CORE_ROLE_COUNT; ++failure_role) {
		profile_context_t ctx = { .fail_pin_page = (int)failure_role };
		dma_domain_t domain;
		dma_object_t objects[XHCI_CORE_ROLE_COUNT];
		uint64_t iovas[XHCI_CORE_ROLE_COUNT];
		TEST_CHECK(dma_domain_init(&domain, XHCI_IOVA_BASE,
			XHCI_IOVA_LIMIT, XHCI_OWNER_GENERATION) == 0);
		TEST_CHECK(dma_domain_attach(&domain, 0x20,
			XHCI_OWNER_GENERATION) == 0);
		unsigned mapped = 0;
		unsigned created = 0;
		int ret = 0;
		for(unsigned i = 0; i <= failure_role; ++i) {
			TEST_CHECK(dma_domain_map(&domain,
				DMA_IOVA_PAGE_SIZE, 0, core_roles[i].direction,
				&iovas[i]) == 0);
			mapped++;
			ret = dma_object_create(&objects[i],
				&profile_object_backend, &ctx, i + 1U,
				XHCI_OWNER_GENERATION,
				(uint64_t)i * DMA_IOVA_PAGE_SIZE,
				DMA_IOVA_PAGE_SIZE, core_roles[i].direction);
			if(ret != 0) break;
			created++;
		}
		TEST_CHECK(ret == -ENOMEM);
		TEST_CHECK(created == failure_role);
		TEST_CHECK(ctx.pins == failure_role);
		/* 失败后按反向顺序 unmap 已建立 mapping、释放已 pin object。 */
		for(unsigned i = created; i > 0; --i) {
			unsigned index = i - 1U;
			TEST_CHECK(dma_object_release(&objects[index]) == 0);
			TEST_CHECK(dma_object_state(&objects[index])
				== DMA_OBJECT_RELEASED);
		}
		for(unsigned i = mapped; i > 0; --i) {
			unsigned index = i - 1U;
			TEST_CHECK(dma_domain_unmap(&domain, iovas[index],
				DMA_IOVA_PAGE_SIZE) == 0);
		}
		TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 0);
		TEST_CHECK(ctx.pins == 0 && ctx.unpins == created);
		TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_BLOCKED);
		TEST_CHECK(dma_domain_requester_count(&domain) == 1);
		TEST_CHECK(dma_domain_detach(&domain, 0x20,
			XHCI_OWNER_GENERATION) == 0);
	}
	return true;
}

static bool profile_roles_test(void) {
	TEST_CHECK(profile_role_count(0) == 10);
	TEST_CHECK(profile_role_count(1) == 12);
	TEST_CHECK(profile_role_count(16) == 27);
	TEST_CHECK(profile_role_count(17) == 0);

	profile_context_t ctx = { .fail_pin_page = -1 };
	dma_domain_t domain;
	dma_object_t objects[XHCI_CORE_ROLE_COUNT];
	uint64_t iovas[XHCI_CORE_ROLE_COUNT];
	TEST_CHECK(dma_domain_init(&domain, XHCI_IOVA_BASE, XHCI_IOVA_LIMIT,
		XHCI_OWNER_GENERATION) == 0);
	TEST_CHECK(dma_domain_attach(&domain, 0x20, XHCI_OWNER_GENERATION) == 0);

	for(unsigned i = 0; i < XHCI_CORE_ROLE_COUNT; ++i) {
		iovas[i] = 0;
		TEST_CHECK(core_roles[i].name != NULL);
		TEST_CHECK(dma_domain_map(&domain, DMA_IOVA_PAGE_SIZE, 0,
			core_roles[i].direction, &iovas[i]) == 0);
		TEST_CHECK((iovas[i] & (DMA_IOVA_PAGE_SIZE - 1U)) == 0);
		TEST_CHECK(iovas[i] >= XHCI_IOVA_BASE
			&& iovas[i] + DMA_IOVA_PAGE_SIZE <= XHCI_IOVA_LIMIT);
		TEST_CHECK(dma_domain_contains(&domain, iovas[i],
			DMA_IOVA_PAGE_SIZE, core_roles[i].direction));
		if(core_roles[i].direction == DMA_IOVA_DIR_TO_DEVICE)
			TEST_CHECK(!dma_domain_contains(&domain, iovas[i],
				DMA_IOVA_PAGE_SIZE, DMA_IOVA_DIR_FROM_DEVICE));
		else if(core_roles[i].direction == DMA_IOVA_DIR_FROM_DEVICE)
			TEST_CHECK(!dma_domain_contains(&domain, iovas[i],
				DMA_IOVA_PAGE_SIZE, DMA_IOVA_DIR_TO_DEVICE));
		else {
			TEST_CHECK(dma_domain_contains(&domain, iovas[i],
				DMA_IOVA_PAGE_SIZE, DMA_IOVA_DIR_TO_DEVICE));
			TEST_CHECK(dma_domain_contains(&domain, iovas[i],
				DMA_IOVA_PAGE_SIZE, DMA_IOVA_DIR_FROM_DEVICE));
		}
		TEST_CHECK(dma_object_create(&objects[i], &profile_object_backend,
			&ctx, i + 1U, XHCI_OWNER_GENERATION,
			(uint64_t)i * DMA_IOVA_PAGE_SIZE, DMA_IOVA_PAGE_SIZE,
			core_roles[i].direction) == 0);
		TEST_CHECK(dma_object_state(&objects[i]) == DMA_OBJECT_ACTIVE);
		TEST_CHECK(dma_object_pinned_pages(&objects[i]) == 1);
		TEST_CHECK(dma_object_references(&objects[i]) == 1);
		TEST_CHECK(dma_object_page_pin_count(&objects[i], 0) == 1);
	}
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == XHCI_CORE_ROLE_COUNT);
	for(unsigned i = 0; i < XHCI_CORE_ROLE_COUNT; ++i) {
		for(unsigned j = i + 1U; j < XHCI_CORE_ROLE_COUNT; ++j) {
			uint64_t end = iovas[i] + DMA_IOVA_PAGE_SIZE;
			TEST_CHECK(end <= iovas[j] || iovas[j] + DMA_IOVA_PAGE_SIZE
				<= iovas[i]);
		}
	}
	TEST_CHECK(ctx.pins == XHCI_CORE_ROLE_COUNT);
	TEST_CHECK(ctx.unpins == 0);
	TEST_CHECK(dma_domain_allow(&domain) == 0);
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_ALLOWING);

	/* 统一撤销前置：先 block，再按映射/对象反向 unmap/unpin。 */
	TEST_CHECK(dma_domain_block(&domain) == 0);
	for(unsigned i = XHCI_CORE_ROLE_COUNT; i > 0; --i) {
		unsigned index = i - 1U;
		TEST_CHECK(dma_domain_unmap(&domain, iovas[index],
			DMA_IOVA_PAGE_SIZE) == 0);
		TEST_CHECK(dma_object_release(&objects[index]) == 0);
		TEST_CHECK(dma_object_state(&objects[index]) == DMA_OBJECT_RELEASED);
		TEST_CHECK(dma_object_pinned_pages(&objects[index]) == 0);
	}
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 0);
	TEST_CHECK(ctx.pins == 0);
	TEST_CHECK(ctx.unpins == XHCI_CORE_ROLE_COUNT);
	TEST_CHECK(dma_domain_detach(&domain, 0x20, XHCI_OWNER_GENERATION) == 0);
	TEST_CHECK(dma_domain_requester_count(&domain) == 0);
	return true;
}

static bool profile_failure_test(void) {
	for(unsigned role = 0; role < XHCI_CORE_ROLE_COUNT; ++role) {
		profile_context_t ctx = { .fail_pin_page = (int)role };
		dma_object_t object;
		TEST_CHECK(dma_object_create(&object, &profile_object_backend,
			&ctx, role + 1U, XHCI_OWNER_GENERATION,
			(uint64_t)role * DMA_IOVA_PAGE_SIZE, DMA_IOVA_PAGE_SIZE,
			core_roles[role].direction) == -ENOMEM);
		TEST_CHECK(ctx.pins == 0);
		TEST_CHECK(ctx.unpins == 0);
		TEST_CHECK(dma_object_state(&object) == DMA_OBJECT_RELEASED);
		TEST_CHECK(dma_object_pinned_pages(&object) == 0);
	}
	return true;
}

typedef struct profile_msix_state {
	device_irq_route_msix_identity_t expected;
	uint64_t address;
	uint32_t data;
	bool masked;
	bool written;
	int fail_write;
	int fail_read;
	unsigned writes;
	unsigned reads;
	unsigned uninstalls;
} profile_msix_state_t;

static int profile_msix_write(void *private,
		const device_irq_route_msix_identity_t *identity,
		uint64_t address, uint32_t data, bool masked) {
	profile_msix_state_t *ctx = private;
	ctx->writes++;
	if(ctx->fail_write == (int)ctx->writes) return -EIO;
	if(identity->segment != ctx->expected.segment
			|| identity->bus != ctx->expected.bus
			|| identity->device != ctx->expected.device
			|| identity->function != ctx->expected.function
			|| identity->table_entry != ctx->expected.table_entry)
		return -ENOENT;
	ctx->address = address;
	ctx->data = data;
	ctx->masked = masked;
	ctx->written = true;
	return 0;
}

static int profile_msix_read(void *private,
		const device_irq_route_msix_identity_t *identity,
		uint64_t *address, uint32_t *data, bool *masked) {
	profile_msix_state_t *ctx = private;
	ctx->reads++;
	if(ctx->fail_read == (int)ctx->reads) return -EIO;
	if(!ctx->written || identity->segment != ctx->expected.segment
			|| identity->bus != ctx->expected.bus
			|| identity->device != ctx->expected.device
			|| identity->function != ctx->expected.function
			|| identity->table_entry != ctx->expected.table_entry)
		return -ENOENT;
	*address = ctx->address;
	*data = ctx->data;
	*masked = ctx->masked;
	return 0;
}

static int profile_msix_uninstall(void *private,
		const device_irq_route_msix_identity_t *identity) {
	profile_msix_state_t *ctx = private;
	if(identity->segment != ctx->expected.segment
			|| identity->bus != ctx->expected.bus
			|| identity->device != ctx->expected.device
			|| identity->function != ctx->expected.function
			|| identity->table_entry != ctx->expected.table_entry)
		return -ENOENT;
	if(!ctx->masked) return -EIO;
	ctx->uninstalls++;
	return 0;
}

static const device_irq_route_msix_backend_t profile_msix_backend = {
	.write_entry = profile_msix_write,
	.read_entry = profile_msix_read,
	.uninstall = profile_msix_uninstall,
};

#define XHCI_PROFILE_CHECK(condition)                                          \
	do {                                                                       \
		if(!(condition)) return -EIO;                                          \
	} while(0)

typedef struct xhci_revoke_context {
	profile_context_t pins;
	dma_domain_t *domain;
	dma_object_t *objects;
	dma_revoke_entry_t *entries;
	device_irq_route_msix_t *route;
	device_irq_route_msix_t msix_route;
	profile_msix_state_t msix;
	char log[16];
	unsigned log_count;
	int fail_step;
	bool quarantine_first_object;
} xhci_revoke_context_t;

static void xhci_log(xhci_revoke_context_t *ctx, char event) {
	if(ctx->log_count < sizeof(ctx->log))
		ctx->log[ctx->log_count++] = event;
}

static int profile_quiesce_driver(void *context) {
	xhci_revoke_context_t *ctx = context;
	XHCI_PROFILE_CHECK(dma_domain_state(ctx->domain) == DMA_DOMAIN_BLOCKED);
	XHCI_PROFILE_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	XHCI_PROFILE_CHECK(dma_iova_mapping_count(&ctx->domain->iova)
		== XHCI_CORE_ROLE_COUNT);
	XHCI_PROFILE_CHECK(ctx->pins.pins == XHCI_CORE_ROLE_COUNT);
	xhci_log(ctx, 'q');
	return ctx->fail_step == 1 ? -EIO : 0;
}

static int profile_mask_interrupt(void *context) {
	xhci_revoke_context_t *ctx = context;
	XHCI_PROFILE_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	XHCI_PROFILE_CHECK(dma_iova_mapping_count(&ctx->domain->iova)
		== XHCI_CORE_ROLE_COUNT);
	XHCI_PROFILE_CHECK(ctx->pins.pins == XHCI_CORE_ROLE_COUNT);
	xhci_log(ctx, 'm');
	if(ctx->fail_step == 2) return -EIO;
	int ret = device_irq_route_msix_mask(ctx->route);
	if(ret != 0) return ret;
	XHCI_PROFILE_CHECK(device_irq_route_msix_state(ctx->route)
		== DEVICE_IRQ_ROUTE_MSIX_MASKED);
	return 0;
}

static int profile_disable_bus_master(void *context) {
	xhci_revoke_context_t *ctx = context;
	XHCI_PROFILE_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	XHCI_PROFILE_CHECK(dma_iova_mapping_count(&ctx->domain->iova)
		== XHCI_CORE_ROLE_COUNT);
	xhci_log(ctx, 'd');
	return ctx->fail_step == 3 ? -EIO : 0;
}

static int profile_stop_device(void *context) {
	xhci_revoke_context_t *ctx = context;
	XHCI_PROFILE_CHECK(dma_domain_requester_count(ctx->domain) == 1);
	XHCI_PROFILE_CHECK(dma_iova_mapping_count(&ctx->domain->iova)
		== XHCI_CORE_ROLE_COUNT);
	xhci_log(ctx, 's');
	return ctx->fail_step == 4 ? -EIO : 0;
}

static int profile_invalidate_iotlb(void *context) {
	xhci_revoke_context_t *ctx = context;
	XHCI_PROFILE_CHECK(dma_domain_requester_count(ctx->domain) == 0);
	XHCI_PROFILE_CHECK(dma_iova_mapping_count(&ctx->domain->iova)
		== XHCI_CORE_ROLE_COUNT);
	xhci_log(ctx, 'i');
	if(ctx->fail_step == 5) return -EIO;
	if(ctx->quarantine_first_object)
		XHCI_PROFILE_CHECK(dma_object_quarantine(&ctx->objects[0]) == 0);
	return 0;
}

static const dma_revoke_ops_t profile_revoke_ops = {
	.quiesce_driver = profile_quiesce_driver,
	.mask_interrupt = profile_mask_interrupt,
	.disable_bus_master = profile_disable_bus_master,
	.stop_device = profile_stop_device,
	.invalidate_iotlb = profile_invalidate_iotlb,
};

static bool profile_setup_revoke(xhci_revoke_context_t *ctx,
		dma_domain_t *domain, dma_object_t *objects,
		dma_revoke_entry_t *entries) {
	*ctx = (xhci_revoke_context_t) {
		.pins = { .fail_pin_page = -1 },
		.domain = domain,
		.objects = objects,
		.entries = entries,
	};
	TEST_CHECK(dma_domain_init(domain, XHCI_IOVA_BASE, XHCI_IOVA_LIMIT,
		XHCI_OWNER_GENERATION) == 0);
	TEST_CHECK(dma_domain_attach(domain, 0x20, XHCI_OWNER_GENERATION) == 0);
	for(unsigned i = 0; i < XHCI_CORE_ROLE_COUNT; ++i) {
		entries[i].object = &objects[i];
		entries[i].length = DMA_IOVA_PAGE_SIZE;
		TEST_CHECK(dma_domain_map(domain, DMA_IOVA_PAGE_SIZE, 0,
			core_roles[i].direction, &entries[i].iova) == 0);
		TEST_CHECK(dma_object_create(&objects[i], &profile_object_backend,
			&ctx->pins, i + 1U, XHCI_OWNER_GENERATION,
			(uint64_t)i * DMA_IOVA_PAGE_SIZE, DMA_IOVA_PAGE_SIZE,
			core_roles[i].direction) == 0);
	}
	TEST_CHECK(ctx->pins.pins == XHCI_CORE_ROLE_COUNT);
	TEST_CHECK(ctx->pins.unpins == 0);
	TEST_CHECK(dma_domain_allow(domain) == 0);
	ctx->msix.expected = (device_irq_route_msix_identity_t) {
		.segment = 0, .bus = 0, .device = 4, .function = 0,
		.table_entry = 0,
	};
	TEST_CHECK(device_irq_route_msix_acquire(&ctx->msix_route,
		&profile_msix_backend, &ctx->msix, &ctx->msix.expected, 0x40,
		0xfee00000, 0x4040, XHCI_OWNER_GENERATION) == 0);
	ctx->route = &ctx->msix_route;
	TEST_CHECK(device_irq_route_msix_install_masked(&ctx->msix_route) == 0);
	TEST_CHECK(device_irq_route_msix_unmask(&ctx->msix_route) == 0);
	TEST_CHECK(device_irq_route_msix_state(&ctx->msix_route)
		== DEVICE_IRQ_ROUTE_MSIX_UNMASKED);
	return true;
}

static bool profile_teardown_test(void) {
	xhci_revoke_context_t ctx;
	dma_domain_t domain;
	dma_object_t objects[XHCI_CORE_ROLE_COUNT];
	dma_revoke_entry_t entries[XHCI_CORE_ROLE_COUNT];
	TEST_CHECK(profile_setup_revoke(&ctx, &domain, objects, entries));

	dma_domain_revoke_t revoke;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries,
		XHCI_CORE_ROLE_COUNT, XHCI_OWNER_GENERATION, 0x20, &ctx,
		&profile_revoke_ops) == 0);
	TEST_CHECK(dma_domain_revoke_run(&revoke) == 0);
	TEST_CHECK(dma_domain_revoke_state(&revoke) == DMA_REVOKE_RELEASED);
	TEST_CHECK(ctx.log_count == 5);
	TEST_CHECK(ctx.log[0] == 'q' && ctx.log[1] == 'm' && ctx.log[2] == 'd'
		&& ctx.log[3] == 's' && ctx.log[4] == 'i');
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_BLOCKED);
	TEST_CHECK(dma_domain_requester_count(&domain) == 0);
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 0);
	TEST_CHECK(ctx.pins.pins == 0 && ctx.pins.unpins == XHCI_CORE_ROLE_COUNT);
	TEST_CHECK(ctx.msix.masked);
	TEST_CHECK(device_irq_route_msix_state(&ctx.msix_route)
		== DEVICE_IRQ_ROUTE_MSIX_MASKED);
	for(unsigned i = 0; i < XHCI_CORE_ROLE_COUNT; ++i) {
		TEST_CHECK(dma_object_state(&objects[i]) == DMA_OBJECT_RELEASED);
		TEST_CHECK(dma_object_pinned_pages(&objects[i]) == 0);
	}
	TEST_CHECK(device_irq_route_msix_revoke(&ctx.msix_route) == 0);
	TEST_CHECK(device_irq_route_msix_state(&ctx.msix_route)
		== DEVICE_IRQ_ROUTE_MSIX_REVOKED);
	TEST_CHECK(ctx.msix.uninstalls == 1);
	return true;
}

static bool profile_teardown_failure_test(void) {
	for(int failure = 1; failure <= 5; ++failure) {
		xhci_revoke_context_t ctx;
		dma_domain_t domain;
		dma_object_t objects[XHCI_CORE_ROLE_COUNT];
		dma_revoke_entry_t entries[XHCI_CORE_ROLE_COUNT];
		TEST_CHECK(profile_setup_revoke(&ctx, &domain, objects, entries));
		ctx.fail_step = failure;
		dma_domain_revoke_t revoke;
		TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries,
			XHCI_CORE_ROLE_COUNT, XHCI_OWNER_GENERATION, 0x20, &ctx,
			&profile_revoke_ops) == 0);
		TEST_CHECK(dma_domain_revoke_run(&revoke) == -EIO);
		TEST_CHECK(dma_domain_revoke_state(&revoke)
			== DMA_REVOKE_QUARANTINED);
		TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_QUARANTINED);
		TEST_CHECK(dma_domain_requester_count(&domain)
			== (failure < 5 ? 1u : 0u));
		TEST_CHECK(dma_iova_mapping_count(&domain.iova)
			== XHCI_CORE_ROLE_COUNT);
		TEST_CHECK(ctx.pins.pins == XHCI_CORE_ROLE_COUNT);
		TEST_CHECK(ctx.pins.unpins == 0);
		for(unsigned i = 0; i < XHCI_CORE_ROLE_COUNT; ++i) {
			TEST_CHECK(dma_object_state(&objects[i])
				== DMA_OBJECT_QUARANTINED);
			TEST_CHECK(dma_object_pinned_pages(&objects[i]) == 1);
		}
		device_irq_route_msix_state_t route_state =
			device_irq_route_msix_state(&ctx.msix_route);
		TEST_CHECK(route_state == (failure <= 2
			? DEVICE_IRQ_ROUTE_MSIX_UNMASKED
			: DEVICE_IRQ_ROUTE_MSIX_MASKED));
		TEST_CHECK(ctx.msix.uninstalls == 0);
	}

	/* MSI-X mask 写入失败：domain 进入 quarantine，route faulted，不 uninstall。 */
	xhci_revoke_context_t ctx;
	dma_domain_t domain;
	dma_object_t objects[XHCI_CORE_ROLE_COUNT];
	dma_revoke_entry_t entries[XHCI_CORE_ROLE_COUNT];
	TEST_CHECK(profile_setup_revoke(&ctx, &domain, objects, entries));
	ctx.msix.fail_write = (int)ctx.msix.writes + 1;
	dma_domain_revoke_t revoke;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries,
		XHCI_CORE_ROLE_COUNT, XHCI_OWNER_GENERATION, 0x20, &ctx,
		&profile_revoke_ops) == 0);
	TEST_CHECK(dma_domain_revoke_run(&revoke) == -EIO);
	TEST_CHECK(dma_domain_revoke_state(&revoke) == DMA_REVOKE_QUARANTINED);
	TEST_CHECK(device_irq_route_msix_state(&ctx.msix_route)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	TEST_CHECK(ctx.msix.uninstalls == 0);
	TEST_CHECK(ctx.log_count == 2 && ctx.log[0] == 'q' && ctx.log[1] == 'm');
	TEST_CHECK(ctx.pins.pins == XHCI_CORE_ROLE_COUNT);
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == XHCI_CORE_ROLE_COUNT);

	/* unpin 阶段失败：已 unmapped 也不能发布整个 profile RELEASED。 */
	TEST_CHECK(profile_setup_revoke(&ctx, &domain, objects, entries));
	ctx.quarantine_first_object = true;
	TEST_CHECK(dma_domain_revoke_init(&revoke, &domain, entries,
		XHCI_CORE_ROLE_COUNT, XHCI_OWNER_GENERATION, 0x20, &ctx,
		&profile_revoke_ops) == 0);
	TEST_CHECK(dma_domain_revoke_run(&revoke) == -EBUSY);
	TEST_CHECK(dma_domain_revoke_state(&revoke) == DMA_REVOKE_QUARANTINED);
	TEST_CHECK(dma_domain_state(&domain) == DMA_DOMAIN_QUARANTINED);
	TEST_CHECK(dma_iova_mapping_count(&domain.iova) == 0);
	TEST_CHECK(ctx.pins.pins == XHCI_CORE_ROLE_COUNT);
	TEST_CHECK(ctx.pins.unpins == 0);
	TEST_CHECK(device_irq_route_msix_state(&ctx.msix_route)
		== DEVICE_IRQ_ROUTE_MSIX_MASKED);
	return true;
}

bool xhci_profile_test(void) {
	return profile_roles_test() && profile_failure_test()
		&& profile_scratchpad_roles_test(1)
		&& profile_scratchpad_roles_test(XHCI_SCRATCHPAD_MAX)
		&& profile_partial_setup_failure_test()
		&& profile_teardown_test() && profile_teardown_failure_test();
}
