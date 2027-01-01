#include "test.h"

#include <kernel/device_irq_route_msix.h>

typedef struct fake_msix {
	device_irq_route_msix_identity_t expected;
	uint64_t address;
	uint32_t data;
	bool masked;
	bool written;
	bool corrupt_address;
	bool corrupt_data;
	bool corrupt_mask;
	int fail_write;
	int fail_read;
	int fail_uninstall;
	unsigned writes;
	unsigned reads;
	unsigned uninstalls;
	char sequence[32];
	unsigned sequence_count;
} fake_msix_t;

static void fake_log(fake_msix_t *ctx, char event) {
	if(ctx->sequence_count < sizeof(ctx->sequence))
		ctx->sequence[ctx->sequence_count++] = event;
}

static int identity_matches(const fake_msix_t *ctx,
		const device_irq_route_msix_identity_t *identity) {
	return identity && identity->segment == ctx->expected.segment
		&& identity->bus == ctx->expected.bus
		&& identity->device == ctx->expected.device
		&& identity->function == ctx->expected.function
		&& identity->table_entry == ctx->expected.table_entry;
}

static int fake_write(void *private,
		const device_irq_route_msix_identity_t *identity,
		uint64_t address, uint32_t data, bool masked) {
	fake_msix_t *ctx = private;
	fake_log(ctx, 'w');
	ctx->writes++;
	if(ctx->fail_write == (int)ctx->writes) return -EIO;
	if(!identity_matches(ctx, identity)) return -ENOENT;
	ctx->address = address;
	ctx->data = data;
	ctx->masked = masked;
	ctx->written = true;
	return 0;
}

static int fake_read(void *private,
		const device_irq_route_msix_identity_t *identity,
		uint64_t *address, uint32_t *data, bool *masked) {
	fake_msix_t *ctx = private;
	fake_log(ctx, 'r');
	ctx->reads++;
	if(ctx->fail_read == (int)ctx->reads) return -EIO;
	if(!ctx->written || !identity_matches(ctx, identity)) return -ENOENT;
	*address = ctx->corrupt_address ? ctx->address + 4U : ctx->address;
	*data = ctx->corrupt_data ? ctx->data ^ 1U : ctx->data;
	*masked = ctx->corrupt_mask ? !ctx->masked : ctx->masked;
	return 0;
}

static int fake_uninstall(void *private,
		const device_irq_route_msix_identity_t *identity) {
	fake_msix_t *ctx = private;
	fake_log(ctx, 'u');
	ctx->uninstalls++;
	if(ctx->fail_uninstall == (int)ctx->uninstalls) return -EIO;
	if(!identity_matches(ctx, identity)) return -ENOENT;
	if(!ctx->masked) return -EIO;
	return 0;
}

static const device_irq_route_msix_backend_t fake_backend = {
	.write_entry = fake_write,
	.read_entry = fake_read,
	.uninstall = fake_uninstall,
};

static void fake_reset(fake_msix_t *ctx) {
	*ctx = (fake_msix_t) {
		.expected = { .segment = 0, .bus = 0, .device = 4,
			.function = 0, .table_entry = 0 },
	};
}

static bool acquire_validation_test(void) {
	fake_msix_t ctx;
	fake_reset(&ctx);
	device_irq_route_msix_t route;
	device_irq_route_msix_identity_t identity = ctx.expected;
	TEST_CHECK(device_irq_route_msix_acquire(NULL, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == -EINVAL);
	TEST_CHECK(device_irq_route_msix_acquire(&route, NULL, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == -EINVAL);
	device_irq_route_msix_backend_t missing = fake_backend;
	missing.uninstall = NULL;
	TEST_CHECK(device_irq_route_msix_acquire(&route, &missing, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == -EINVAL);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		NULL, 0x40, 0xfee00000, 0x4040, 1) == -EINVAL);
	device_irq_route_msix_identity_t bad = identity;
	bad.device = 32;
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&bad, 0x40, 0xfee00000, 0x4040, 1) == -EINVAL);
	bad = identity;
	bad.function = 8;
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&bad, 0x40, 0xfee00000, 0x4040, 1) == -EINVAL);
	bad = identity;
	bad.table_entry = 2048;
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&bad, 0x40, 0xfee00000, 0x4040, 1) == -EINVAL);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0, 0xfee00000, 0x4040, 1) == -EINVAL);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00002, 0x4040, 1) == -EINVAL);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x0041, 1) == -EINVAL);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == 0);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_ACQUIRED);
	TEST_CHECK(device_irq_route_msix_state(NULL)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	TEST_CHECK(device_irq_route_msix_unmask(&route) == -EPERM);
	TEST_CHECK(device_irq_route_msix_mask(&route) == -EPERM);
	TEST_CHECK(device_irq_route_msix_revoke(&route) == -EPERM);
	TEST_CHECK(ctx.writes == 0 && ctx.reads == 0 && ctx.uninstalls == 0);
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == 0);
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == -EALREADY);
	return true;
}

static bool route_lifecycle_test(void) {
	fake_msix_t ctx;
	fake_reset(&ctx);
	device_irq_route_msix_identity_t identity = ctx.expected;
	identity.segment = 1;
	identity.bus = 2;
	identity.device = 5;
	identity.function = 3;
	identity.table_entry = 255;
	ctx.expected = identity;
	device_irq_route_msix_t route;
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x42, 0xfee01234, 0x4242, 9) == 0);
	TEST_CHECK(route.owner_generation == 9);
	TEST_CHECK(route.vector == 0x42);
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == 0);
	TEST_CHECK(ctx.writes == 1 && ctx.reads == 1);
	TEST_CHECK(ctx.masked && ctx.address == 0xfee01234
		&& ctx.data == 0x4242);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_INSTALLED_MASKED);

	TEST_CHECK(device_irq_route_msix_unmask(&route) == 0);
	TEST_CHECK(ctx.writes == 2 && ctx.reads == 2 && !ctx.masked);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_UNMASKED);
	TEST_CHECK(device_irq_route_msix_unmask(&route) == -EALREADY);

	TEST_CHECK(device_irq_route_msix_mask(&route) == 0);
	TEST_CHECK(ctx.writes == 3 && ctx.reads == 3 && ctx.masked);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_MASKED);
	TEST_CHECK(device_irq_route_msix_mask(&route) == 0);
	TEST_CHECK(ctx.writes == 4 && ctx.reads == 4 && ctx.masked);

	TEST_CHECK(device_irq_route_msix_unmask(&route) == 0);
	uint64_t writes_before = ctx.writes;
	uint64_t reads_before = ctx.reads;
	uint64_t uninstalls_before = ctx.uninstalls;
	ctx.sequence_count = 0;
	TEST_CHECK(device_irq_route_msix_revoke(&route) == 0);
	TEST_CHECK(ctx.writes == writes_before + 1);
	TEST_CHECK(ctx.reads == reads_before + 1);
	TEST_CHECK(ctx.uninstalls == uninstalls_before + 1);
	TEST_CHECK(ctx.sequence_count == 3);
	TEST_CHECK(ctx.sequence[0] == 'w' && ctx.sequence[1] == 'r'
		&& ctx.sequence[2] == 'u');
	TEST_CHECK(ctx.masked);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_REVOKED);
	TEST_CHECK(device_irq_route_msix_revoke(&route) == -EALREADY);
	TEST_CHECK(device_irq_route_msix_unmask(&route) == -EPERM);
	TEST_CHECK(device_irq_route_msix_mask(&route) == -EPERM);
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == -EPERM);
	return true;
}

static bool route_failure_test(void) {
	fake_msix_t ctx;
	fake_reset(&ctx);
	device_irq_route_msix_identity_t identity = ctx.expected;
	device_irq_route_msix_t route;

	/* install-masked 写失败：停在 FAULTED，不能 unmask。 */
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == 0);
	ctx.fail_write = 1;
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == -EIO);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	TEST_CHECK(device_irq_route_msix_unmask(&route) == -EPERM);
	ctx.fail_write = 0;
	TEST_CHECK(device_irq_route_msix_revoke(&route) == 0);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_REVOKED);

	/* install 后 readback 的 address 不匹配：不能进入 INSTALLED_MASKED。 */
	fake_reset(&ctx);
	ctx.corrupt_address = true;
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == 0);
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == -EIO);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	TEST_CHECK(ctx.uninstalls == 0);

	/* unmask 后 readback 仍显示 masked：标记 FAULTED，随后 mask/revoke 可收敛。 */
	fake_reset(&ctx);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == 0);
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == 0);
	ctx.corrupt_mask = true;
	TEST_CHECK(device_irq_route_msix_unmask(&route) == -EIO);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	TEST_CHECK(ctx.uninstalls == 0);
	ctx.corrupt_mask = false;
	TEST_CHECK(device_irq_route_msix_revoke(&route) == 0);
	TEST_CHECK(ctx.masked && ctx.uninstalls == 1);

	/* mask 失败不调用 uninstall；revoke 中 mask 失败同样不拆 route。 */
	fake_reset(&ctx);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == 0);
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == 0);
	TEST_CHECK(device_irq_route_msix_unmask(&route) == 0);
	ctx.fail_write = (int)ctx.writes + 1;
	TEST_CHECK(device_irq_route_msix_mask(&route) == -EIO);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	TEST_CHECK(ctx.uninstalls == 0);
	ctx.fail_write = (int)ctx.writes + 1;
	TEST_CHECK(device_irq_route_msix_revoke(&route) == -EIO);
	TEST_CHECK(ctx.uninstalls == 0);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	ctx.fail_write = 0;
	TEST_CHECK(device_irq_route_msix_revoke(&route) == 0);
	TEST_CHECK(ctx.uninstalls == 1);

	/* uninstall 失败：entry 保持 masked，route 进入 FAULTED，可重试。 */
	fake_reset(&ctx);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == 0);
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == 0);
	TEST_CHECK(device_irq_route_msix_unmask(&route) == 0);
	ctx.fail_uninstall = 1;
	TEST_CHECK(device_irq_route_msix_revoke(&route) == -EIO);
	TEST_CHECK(ctx.masked && ctx.uninstalls == 1);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	ctx.fail_uninstall = 0;
	TEST_CHECK(device_irq_route_msix_revoke(&route) == 0);
	TEST_CHECK(ctx.uninstalls == 2);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_REVOKED);

	/* readback data 不匹配也要拒绝。 */
	fake_reset(&ctx);
	TEST_CHECK(device_irq_route_msix_acquire(&route, &fake_backend, &ctx,
		&identity, 0x40, 0xfee00000, 0x4040, 1) == 0);
	ctx.corrupt_data = true;
	TEST_CHECK(device_irq_route_msix_install_masked(&route) == -EIO);
	TEST_CHECK(device_irq_route_msix_state(&route)
		== DEVICE_IRQ_ROUTE_MSIX_FAULTED);
	return true;
}

bool irq_route_msix_test(void) {
	return acquire_validation_test() && route_lifecycle_test()
		&& route_failure_test();
}
