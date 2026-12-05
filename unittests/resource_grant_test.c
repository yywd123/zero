#include <errno.h>

#include <kernel/resource_grant.h>
#include <kernel/physical_resource_registry.h>
#include <kernel/resource_grant_mmio.h>
#include <kernel/resource_grant_pio.h>
#include <zero/experimental/resource_grant.h>

#include "test.h"

static uint32_t scratch;

static uint32_t make_pio_space(uint64_t rights) {
	uint32_t index = RESOURCE_GRANT_CAPACITY;
	TEST_CHECK(resource_grant_root_create(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO, 0, 0x10000, rights,
		&index) == 0);
	return index;
}

static bool pio_leaf_and_shape_test(void) {
	resource_grant_table_reset();
	uint32_t space = make_pio_space(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK);
	uint32_t leaf = 0;
	/* 空间内、权利衰减：合法。 */
	TEST_CHECK(resource_grant_create(space, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &leaf) == 0);
	uint16_t kind = 0;
	uint64_t base = 0, length = 0, rights = 0, parent = 0, generation = 0;
	TEST_CHECK(resource_grant_describe(leaf, &kind, &base, &length, &rights,
		&parent, &generation) == 0);
	TEST_CHECK(kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO);
	TEST_CHECK(base == 0x2f8 && length == 8);
	TEST_CHECK(rights == ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ);
	TEST_CHECK(parent == space + 1 && generation != 0);

	/* 超出空间。 */
	TEST_CHECK(resource_grant_create(space, 0xfff8, 16,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &scratch) == -ERANGE);
	/* 权利超过空间自身持有的权利。 */
	resource_grant_table_reset();
	uint32_t read_space = make_pio_space(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ);
	TEST_CHECK(resource_grant_create(read_space, 0x310, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK, &scratch) == -EPERM);
	/* 同一空间下与已存在的 leaf 重叠。 */
	resource_grant_table_reset();
	space = make_pio_space(ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK);
	leaf = 0;
	TEST_CHECK(resource_grant_create(space, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &leaf) == 0);
	TEST_CHECK(resource_grant_create(space, 0x2fc, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &scratch) == -EBUSY);
	/* 形状：零长度不是一段范围；越出 ISA 端口空间。 */
	TEST_CHECK(resource_grant_create(space, 0x300, 0,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &scratch) == -EINVAL);
	TEST_CHECK(resource_grant_create(space, 0x10000, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &scratch) == -ERANGE);
	/* 未知 kind / 零权利。 */
	TEST_CHECK(resource_grant_root_create(9, 0, 1, 1, &scratch) == -EINVAL);
	TEST_CHECK(resource_grant_create(space, 0x300, 1, 0, &scratch) == -EINVAL);
	return true;
}

static bool no_chain_test(void) {
	resource_grant_table_reset();
	uint32_t space = make_pio_space(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK);
	uint32_t leaf = 0;
	TEST_CHECK(resource_grant_create(space, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK, &leaf) == 0);
	/* leaf 不能再创建 leaf：没有转授链。 */
	TEST_CHECK(resource_grant_create(leaf, 0x2f8, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &scratch) == -EPERM);
	return true;
}

static bool irq_and_mmio_shape_test(void) {
	resource_grant_table_reset();
	uint32_t irq_space = 0;
	TEST_CHECK(resource_grant_root_create(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ, 0,
		RESOURCE_GRANT_ISA_IRQ_LIMIT,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_MASK, &irq_space) == 0);
	uint32_t irq3 = 0;
	TEST_CHECK(resource_grant_create(irq_space, 3, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ARM
			| ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ACK, &irq3) == 0);
	/* 一条 GSI 一项。 */
	TEST_CHECK(resource_grant_create(irq_space, 4, 2,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ARM, &scratch) == -EINVAL);
	/* 超出 GSI 空间。 */
	TEST_CHECK(resource_grant_create(irq_space, RESOURCE_GRANT_ISA_IRQ_LIMIT, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ARM, &scratch) == -ERANGE);

	resource_grant_table_reset();
	uint32_t mmio_space = 0;
	TEST_CHECK(resource_grant_root_create(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO, 0x100000, 0x100000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &mmio_space) == 0);
	uint32_t window = 0;
	TEST_CHECK(resource_grant_create(mmio_space, 0x101000, 0x1000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &window) == 0);
	/* 未按页对齐的窗口不是 MMIO grant。 */
	TEST_CHECK(resource_grant_create(mmio_space, 0x101800, 0x1000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &scratch) == -EINVAL);
	/* 长度也要按页对齐。 */
	TEST_CHECK(resource_grant_create(mmio_space, 0x102000, 0x1800,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &scratch) == -EINVAL);
	return true;
}

/* protected 区间（ECAM 这类 Kernel 独占窗口）不得被 root 再派发一次。 */
static bool mmio_protected_range_test(void) {
	resource_grant_table_reset();
	physical_resource_registry_test_reset();
	TEST_CHECK(physical_resource_registry_protect(0x200000, 0x100000,
		PHYSICAL_RESOURCE_PROTECTED_KERNEL) == 0);
	uint32_t space = 0;
	TEST_CHECK(resource_grant_root_create(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO, 0x100000, 0x200000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &space) == 0);
	uint32_t scratch = 0;
	/* 与 Kernel 独占窗口重叠 → -EPERM，而不是发一份可写租约。 */
	TEST_CHECK(resource_grant_create(space, 0x200000, 0x1000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &scratch) == -EPERM);
	/* 相邻页边界：不重叠就照常放行。 */
	TEST_CHECK(resource_grant_create(space, 0x1ff000, 0x1000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &scratch) == 0);
	physical_resource_registry_test_reset();
	resource_grant_table_reset();
	return true;
}

/*
 * direct-map 别名区间盖的是整段物理窗口（连 PCI MMIO hole 一起），所以它不能
 * 当作"这段不能被派发"的判据：framebuffer BAR 就在里面，而它必须能派发。
 * 真正要挡的是落在 RAM/BUDDY/KERNEL/FIRMWARE 上的窗口。
 */
static bool mmio_direct_map_alias_test(void) {
	resource_grant_table_reset();
	physical_resource_registry_test_reset();
	TEST_CHECK(physical_resource_registry_protect(0, 0x1000000,
		PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS) == 0);
	TEST_CHECK(physical_resource_registry_protect(0, 0x200000,
		PHYSICAL_RESOURCE_PROTECTED_RAM | PHYSICAL_RESOURCE_PROTECTED_BUDDY) == 0);
	uint32_t space = 0;
	TEST_CHECK(resource_grant_root_create(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO, 0, 0x1000000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &space) == 0);
	uint32_t bar = 0;
	/* 别名窗口内、但不是 RAM/固件/内核：必须放行（设备 BAR 的常态）。 */
	TEST_CHECK(resource_grant_create(space, 0x800000, 0x1000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &bar) == 0);
	/* 同样的别名窗口下，落到 RAM 上仍然 -EPERM。 */
	uint32_t scratch = 0;
	TEST_CHECK(resource_grant_create(space, 0x1000, 0x1000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &scratch) == -EPERM);
	physical_resource_registry_test_reset();
	resource_grant_table_reset();
	return true;
}

static bool revoke_and_lease_test(void) {
	resource_grant_table_reset();
	uint32_t space = make_pio_space(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK);
	uint32_t first = 0, second = 0;
	TEST_CHECK(resource_grant_create(space, 0x60, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &first) == 0);
	TEST_CHECK(resource_grant_create(space, 0x64, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &second) == 0);

	/* 有占用时撤销必须失败：后置条件未满足。 */
	TEST_CHECK(resource_grant_lease(first) == 0);
	TEST_CHECK(resource_grant_release(first) == -EBUSY);
	TEST_CHECK(resource_grant_unlease(first) == 0);
	TEST_CHECK(resource_grant_release(first) == 0);

	/* 撤根空间连带剩下的 leaf（深度固定 2）。 */
	TEST_CHECK(resource_grant_lease(second) == 0);
	TEST_CHECK(resource_grant_release(space) == -EBUSY);
	TEST_CHECK(resource_grant_unlease(second) == 0);
	TEST_CHECK(resource_grant_release(space) == 0);
	TEST_CHECK(resource_grant_lease(second) == -EKEYREVOKED);
	TEST_CHECK(resource_grant_create(space, 0x70, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &scratch)
		== -EKEYREVOKED);
	return true;
}

static bool injected_lease_blocks_revoke_test(void) {
	resource_grant_table_reset();
	uint32_t space = make_pio_space(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK);
	uint32_t leaf = 0;
	TEST_CHECK(resource_grant_create(space, 0x60, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &leaf) == 0);
	/* 注入的占用也必须让空间撤销失败。 */
	TEST_CHECK(resource_grant_test_inject_lease(leaf) == 0);
	TEST_CHECK(resource_grant_release(space) == -EBUSY);
	TEST_CHECK(resource_grant_unlease(leaf) == 0);
	TEST_CHECK(resource_grant_release(space) == 0);
	return true;
}

static bool stale_handle_generation_test(void) {
	resource_grant_table_reset();
	uint32_t space = make_pio_space(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK);
	uint32_t leaf = 0;
	TEST_CHECK(resource_grant_create(space, 0x60, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &leaf) == 0);
	uint64_t generation = 0;
	TEST_CHECK(resource_grant_describe(leaf, NULL, NULL, NULL, NULL, NULL,
		&generation) == 0);
	/* 句柄里的代际仍有效。 */
	TEST_CHECK(resource_grant_generation_valid(leaf, generation));
	/* 撤销后同一个下标不再代表那个 grant。 */
	TEST_CHECK(resource_grant_release(leaf) == 0);
	TEST_CHECK(!resource_grant_generation_valid(leaf, generation));
	/* 复用同一个 slot 建立新 grant，旧代际必须仍然无效。 */
	uint32_t reused = 0;
	TEST_CHECK(resource_grant_create(space, 0x64, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &reused) == 0);
	TEST_CHECK(!resource_grant_generation_valid(reused, generation));
	return true;
}

static bool pio_segment_rule_test(void) {
	uint16_t port = 0;
	/* 合法：0x2f8..0x300 内的单字节访问。 */
	TEST_CHECK(resource_grant_pio_segment_ok(0x2f8, 8, 0, 1, &port));
	TEST_CHECK(port == 0x2f8);
	TEST_CHECK(resource_grant_pio_segment_ok(0x2f8, 8, 7, 1, &port));
	TEST_CHECK(port == 0x2ff);
	/* 越界：offset 落在末尾之外。 */
	TEST_CHECK(!resource_grant_pio_segment_ok(0x2f8, 8, 8, 1, &port));
	/* 跨出末尾：offset 7 + width 2。 */
	TEST_CHECK(!resource_grant_pio_segment_ok(0x2f8, 8, 7, 2, &port));
	/* 宽度非法。 */
	TEST_CHECK(!resource_grant_pio_segment_ok(0x2f8, 8, 0, 3, &port));
	/* 端口号溢出。 */
	TEST_CHECK(!resource_grant_pio_segment_ok(0xffff, 2, 1, 2, &port));
	return true;
}

static bool orphan_accounting_test(void) {
	resource_grant_table_reset();
	uint32_t root_index = 0, leaf_index = 0;
	TEST_CHECK(resource_grant_root_create(1, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK
			| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_CLOSE, &root_index) == 0);
	TEST_CHECK(resource_grant_create(root_index, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK, &leaf_index) == 0);
	/* 占用未清时关 cap：不能静默丢，必须计一次 orphan 且范围仍活着。 */
	TEST_CHECK(resource_grant_lease(leaf_index) == 0);
	uint32_t before = resource_grant_orphan_count();
	resource_grant_release_or_orphan(leaf_index);
	TEST_CHECK(resource_grant_orphan_count() == before + 1);
	/* 还能 describe 出来 == 范围仍然 ACTIVE（没有句柄，但没有消失）。 */
	TEST_CHECK(resource_grant_describe(leaf_index, NULL, NULL, NULL, NULL,
		NULL, NULL) == 0);
	/* 同一范围重复记账只算一次。 */
	resource_grant_release_or_orphan(leaf_index);
	TEST_CHECK(resource_grant_orphan_count() == before + 1);
	/* 放掉占用后可以正常撤销：判据是旧代际失效，而不是槽位变 FREE。 */
	uint64_t generation = 0;
	TEST_CHECK(resource_grant_describe(leaf_index, NULL, NULL, NULL, NULL, NULL,
		&generation) == 0);
	TEST_CHECK(resource_grant_unlease(leaf_index) == 0);
	resource_grant_release_or_orphan(leaf_index);
	TEST_CHECK(!resource_grant_generation_valid(leaf_index, generation));
	TEST_CHECK(resource_grant_orphan_count() == before + 1);
	return true;
}

/* MMIO 映射请求的六条拒绝条件（纯形状，不碰地址空间）。 */
static bool mmio_map_shape_test(void) {
	const uint64_t R = ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_READ;
	const uint64_t RW = R | ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_WRITE;
	const uint16_t N = ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_MAP_FIXED_NOREPLACE;
	uint64_t page = RESOURCE_GRANT_MMIO_PAGE_SIZE;
	/* 合法：一个页，可读可写，目标页对齐，flags 只带 NOREPLACE。 */
	TEST_CHECK(resource_grant_mmio_shape_ok(0, page, 0x400000, RW, N) == 0);
	/* 偏移、长度、目标任一未对齐都拒绝。 */
	TEST_CHECK(resource_grant_mmio_shape_ok(1, page, 0x400000, RW, N) == -EINVAL);
	TEST_CHECK(resource_grant_mmio_shape_ok(0, page - 1, 0x400000, RW, N) == -EINVAL);
	TEST_CHECK(resource_grant_mmio_shape_ok(0, page, 0x400001, RW, N) == -EINVAL);
	/* 长度 0、未知 flags、没有读权、越界保护位都拒绝。 */
	TEST_CHECK(resource_grant_mmio_shape_ok(0, 0, 0x400000, RW, N) == -EINVAL);
	TEST_CHECK(resource_grant_mmio_shape_ok(0, page, 0x400000, RW, 0) == -EINVAL);
	TEST_CHECK(resource_grant_mmio_shape_ok(0, page, 0x400000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_WRITE, N) == -EINVAL);
	TEST_CHECK(resource_grant_mmio_shape_ok(0, page, 0x400000,
		RW | (UINT64_C(1) << 40), N) == -EINVAL);
	return true;
}

bool resource_grant_test(void) {
	TEST_CHECK(pio_leaf_and_shape_test());
	TEST_CHECK(no_chain_test());
	TEST_CHECK(irq_and_mmio_shape_test());
	TEST_CHECK(revoke_and_lease_test());
	TEST_CHECK(injected_lease_blocks_revoke_test());
	TEST_CHECK(stale_handle_generation_test());
	TEST_CHECK(pio_segment_rule_test());
	TEST_CHECK(mmio_map_shape_test());
	TEST_CHECK(mmio_protected_range_test());
	TEST_CHECK(mmio_direct_map_alias_test());
	TEST_CHECK(orphan_accounting_test());
	resource_grant_table_reset();
	return true;
}
