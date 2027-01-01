#include "test.h"

#include <kernel/device_irq_route_msix_pci.h>
#include <utils/memutils.h>

typedef struct fake_msix_pci {
	uint8_t config[DEVICE_IRQ_ROUTE_MSIX_PCI_CONFIG_SIZE];
	uint8_t table[0x4000];
	device_irq_route_msix_pci_address_t expected;
	bool drop_enable_write;
	unsigned table_reads;
	unsigned table_writes;
	unsigned config_writes;
	unsigned table_write_sequence[16];
	unsigned table_write_count;
	uint32_t fail_table_read_at;
	uint32_t fail_table_write_at;
} fake_msix_pci_t;

static uint32_t read_le(const uint8_t *bytes, unsigned width) {
	uint32_t value = 0;
	for(unsigned i = 0; i < width; ++i)
		value |= (uint32_t)bytes[i] << (8u * i);
	return value;
}

static void write_le(uint8_t *bytes, unsigned width, uint32_t value) {
	for(unsigned i = 0; i < width; ++i)
		bytes[i] = (uint8_t)(value >> (8u * i));
}

static bool address_matches(const fake_msix_pci_t *ctx,
		const device_irq_route_msix_pci_address_t *address) {
	return address && address->segment == ctx->expected.segment
		&& address->bus == ctx->expected.bus
		&& address->device == ctx->expected.device
		&& address->function == ctx->expected.function;
}

static int fake_read_config(void *private,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t *out) {
	fake_msix_pci_t *ctx = private;
	if(!out || !address_matches(ctx, address)) return -EINVAL;
	if(width != 1u && width != 2u && width != 4u) return -EINVAL;
	if((uint32_t)offset + width > sizeof(ctx->config)) return -ERANGE;
	*out = read_le(&ctx->config[offset], width);
	return 0;
}

static int fake_write_config(void *private,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t value) {
	fake_msix_pci_t *ctx = private;
	if(!address_matches(ctx, address)) return -EINVAL;
	if(width != 1u && width != 2u && width != 4u) return -EINVAL;
	if((uint32_t)offset + width > sizeof(ctx->config)) return -ERANGE;
	ctx->config_writes++;
	if(ctx->drop_enable_write && offset == 0x82u && width == 2u)
		value &= ~0x8000u;
	write_le(&ctx->config[offset], width, value);
	return 0;
}

static int fake_read_table(void *private,
		const device_irq_route_msix_pci_address_t *address,
		uint32_t offset, uint32_t *out) {
	fake_msix_pci_t *ctx = private;
	if(!out || !address_matches(ctx, address)) return -EINVAL;
	ctx->table_reads++;
	if(ctx->fail_table_read_at == ctx->table_reads) return -EIO;
	if(offset + 4u > sizeof(ctx->table) || (offset & 3u) != 0)
		return -ERANGE;
	*out = read_le(&ctx->table[offset], 4u);
	return 0;
}

static int fake_write_table(void *private,
		const device_irq_route_msix_pci_address_t *address,
		uint32_t offset, uint32_t value) {
	fake_msix_pci_t *ctx = private;
	if(!address_matches(ctx, address)) return -EINVAL;
	ctx->table_writes++;
	if(ctx->table_write_count < 16)
		ctx->table_write_sequence[ctx->table_write_count] = offset;
	ctx->table_write_count++;
	if(ctx->fail_table_write_at == ctx->table_writes) return -EIO;
	if(offset + 4u > sizeof(ctx->table) || (offset & 3u) != 0)
		return -ERANGE;
	write_le(&ctx->table[offset], 4u, value);
	return 0;
}

static device_irq_route_msix_pci_ops_t fake_ops = {
	.read_config = fake_read_config,
	.write_config = fake_write_config,
	.read_table = fake_read_table,
	.write_table = fake_write_table,
};

static void fake_reset(fake_msix_pci_t *ctx) {
	memset(ctx, 0, sizeof(*ctx));
	fake_ops.context = ctx;
	ctx->expected = (device_irq_route_msix_pci_address_t) {
		.segment = 0, .bus = 0, .device = 5, .function = 0,
	};
	write_le(&ctx->config[0x06], 2, 0x0010u);
	ctx->config[0x34] = 0x50u;
	/* 0x50 放一个普通的 PM capability，next 指向 0x80 的 MSI-X。 */
	write_le(&ctx->config[0x50], 2, 0x0001u | (0x80u << 8));
	write_le(&ctx->config[0x80], 2, 0x0011u | (0u << 8));
	/* 8 个 table entries，table 在 BAR0 的 0x1000，PBA 在 0x2000。 */
	write_le(&ctx->config[0x82], 2, 7u);
	write_le(&ctx->config[0x84], 4, 0x1000u);
	write_le(&ctx->config[0x88], 4, 0x2000u);
}

static bool discover_test(void) {
	fake_msix_pci_t ctx;
	fake_reset(&ctx);
	device_irq_route_msix_pci_cap_t cap;
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == 0);
	TEST_CHECK(cap.capability_offset == 0x80u && cap.table_size == 8u);
	TEST_CHECK(cap.table_bir == 0 && cap.table_offset == 0x1000u);
	TEST_CHECK(cap.pba_bir == 0 && cap.pba_offset == 0x2000u);
	TEST_CHECK(cap.bar_length == 0x4000u && cap.message_control == 7u);

	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x100, &cap) == -ERANGE);
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		1, 0x4000, &cap) == -ENOTSUP);
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0, &cap) == -EINVAL);
	TEST_CHECK(device_irq_route_msix_pci_discover(NULL, &ctx.expected,
		0, 0x4000, &cap) == -EINVAL);
	device_irq_route_msix_pci_address_t bad = ctx.expected;
	bad.device = 32;
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &bad,
		0, 0x4000, &cap) == -EINVAL);

	/* 没有 capabilities 位。 */
	fake_reset(&ctx);
	write_le(&ctx.config[0x06], 2, 0);
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == -ENOTSUP);

	/* 没有 MSI-X capability。 */
	fake_reset(&ctx);
	write_le(&ctx.config[0x50], 2, 0x0001u);
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == -ENODEV);

	/* capability 指针成环。 */
	fake_reset(&ctx);
	write_le(&ctx.config[0x80], 2, 0x0001u | (0x80u << 8));
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == -ELOOP);

	/* 指针不对齐。 */
	fake_reset(&ctx);
	ctx.config[0x34] = 0x82u;
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == -EIO);

	/* table BIR 不是 allowed_bir。 */
	fake_reset(&ctx);
	write_le(&ctx.config[0x84], 4, 0x1000u | 1u);
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == -ENOTSUP);

	/* table 超出 BAR 末尾。 */
	fake_reset(&ctx);
	write_le(&ctx.config[0x84], 4, 0x3ff0u);
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == -ERANGE);

	/* table_size = 2048，16 KiB table 在 16 KiB BAR 中放不下。 */
	fake_reset(&ctx);
	write_le(&ctx.config[0x82], 2, 0x07ffu);
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == -ERANGE);
	return true;
}

static bool entry_test(void) {
	fake_msix_pci_t ctx;
	fake_reset(&ctx);
	device_irq_route_msix_pci_cap_t cap;
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == 0);

	TEST_CHECK(device_irq_route_msix_pci_write_entry(&fake_ops,
		&ctx.expected, &cap, 0, 0xfee00000u, 0x40u, true) == 0);
	TEST_CHECK(ctx.table_write_count == 5);
	TEST_CHECK(ctx.table_write_sequence[0] == 0x100cu);
	TEST_CHECK(ctx.table_write_sequence[1] == 0x1000u);
	TEST_CHECK(ctx.table_write_sequence[2] == 0x1004u);
	TEST_CHECK(ctx.table_write_sequence[3] == 0x1008u);
	TEST_CHECK(ctx.table_write_sequence[4] == 0x100cu);
	uint64_t address = 0;
	uint32_t data = 0;
	bool masked = false;
	TEST_CHECK(device_irq_route_msix_pci_read_entry(&fake_ops,
		&ctx.expected, &cap, 0, &address, &data, &masked) == 0);
	TEST_CHECK(address == 0xfee00000u && data == 0x40u && masked);

	ctx.table_write_count = 0;
	TEST_CHECK(device_irq_route_msix_pci_write_entry(&fake_ops,
		&ctx.expected, &cap, 0, 0x00000000fee01230u, 0x44u, false) == 0);
	TEST_CHECK(ctx.table_write_count == 4);
	TEST_CHECK(device_irq_route_msix_pci_read_entry(&fake_ops,
		&ctx.expected, &cap, 0, &address, &data, &masked) == 0);
	TEST_CHECK(address == 0x00000000fee01230u && data == 0x44u && !masked);

	/* 越过 table_size 或不存在的 entry 拒绝。 */
	TEST_CHECK(device_irq_route_msix_pci_read_entry(&fake_ops,
		&ctx.expected, &cap, 8, &address, &data, &masked) == -EINVAL);
	TEST_CHECK(device_irq_route_msix_pci_write_entry(&fake_ops,
		&ctx.expected, &cap, 8, 0xfee00000u, 0x40u, true) == -EINVAL);

	/* vector control 的保留位非零：fail closed。 */
	write_le(&ctx.table[0x100c], 4, 0x5u);
	TEST_CHECK(device_irq_route_msix_pci_read_entry(&fake_ops,
		&ctx.expected, &cap, 0, &address, &data, &masked) == -EIO);

	/* table 访问失败向上返回。 */
	write_le(&ctx.table[0x100c], 4, 0x1u);
	ctx.table_reads = 0;
	ctx.fail_table_read_at = 2;
	TEST_CHECK(device_irq_route_msix_pci_read_entry(&fake_ops,
		&ctx.expected, &cap, 0, &address, &data, &masked) == -EIO);
	ctx.table_writes = 0;
	ctx.fail_table_write_at = 2;
	TEST_CHECK(device_irq_route_msix_pci_write_entry(&fake_ops,
		&ctx.expected, &cap, 0, 0xfee00000u, 0x40u, true) == -EIO);
	return true;
}

static bool enable_test(void) {
	fake_msix_pci_t ctx;
	fake_reset(&ctx);
	device_irq_route_msix_pci_cap_t cap;
	TEST_CHECK(device_irq_route_msix_pci_discover(&fake_ops, &ctx.expected,
		0, 0x4000, &cap) == 0);
	bool verified = false;
	TEST_CHECK(device_irq_route_msix_pci_set_enabled(&fake_ops,
		&ctx.expected, &cap, true, &verified) == 0);
	TEST_CHECK(verified);
	TEST_CHECK((read_le(&ctx.config[0x82], 2) & 0x8000u) != 0);
	TEST_CHECK(ctx.config[0x80] == 0x11u && ctx.config[0x81] == 0x00u);

	TEST_CHECK(device_irq_route_msix_pci_set_enabled(&fake_ops,
		&ctx.expected, &cap, false, &verified) == 0);
	TEST_CHECK(verified && (read_le(&ctx.config[0x82], 2) & 0x8000u) == 0);

	ctx.drop_enable_write = true;
	TEST_CHECK(device_irq_route_msix_pci_set_enabled(&fake_ops,
		&ctx.expected, &cap, true, &verified) == -EIO);
	TEST_CHECK(!verified);

	cap.capability_offset = 0x10u;
	TEST_CHECK(device_irq_route_msix_pci_set_enabled(&fake_ops,
		&ctx.expected, &cap, true, &verified) == -EINVAL);
	return true;
}

bool irq_route_msix_pci_test(void) {
	return discover_test() && entry_test() && enable_test();
}
