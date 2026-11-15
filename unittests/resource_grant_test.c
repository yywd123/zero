#include <errno.h>

#include <kernel/resource_grant.h>
#include <zero/experimental/resource_grant.h>

#include "test.h"

static uint32_t scratch;

static uint32_t make_pio_root(uint64_t rights) {
	uint32_t index = RESOURCE_GRANT_CAPACITY;
	TEST_CHECK(resource_grant_root_create(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO, 0, 0x10000, rights,
		&index) == 0);
	return index;
}

static bool pio_subset_reporting_test(void) {
	resource_grant_table_reset();
	uint32_t root = make_pio_root(ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE);
	uint32_t child = 0;
	/* 子集内、权利衰减：合法。 */
	TEST_CHECK(resource_grant_derive(root, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &child) == 0);
	uint16_t kind = 0;
	uint64_t base = 0, length = 0, rights = 0, parent = 0, generation = 0;
	TEST_CHECK(resource_grant_describe(child, &kind, &base, &length, &rights,
		&parent, &generation) == 0);
	TEST_CHECK(kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO);
	TEST_CHECK(base == 0x2f8 && length == 8);
	TEST_CHECK(rights == ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ);
	TEST_CHECK(parent == root + 1 && generation != 0);

	/* 超出父范围。 */
	uint32_t rejected = 0;
	TEST_CHECK(resource_grant_derive(root, 0xfff8, 16,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &rejected) == -ERANGE);
	/* 权利扩张：父只有 READ，子不能要 RW。 */
	uint32_t read_only = 0;
	TEST_CHECK(resource_grant_derive(root, 0x310, 2,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ
			| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE, &read_only) == 0);
	TEST_CHECK(resource_grant_derive(read_only, 0x310, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK, &rejected) == -EPERM);
	/* 与兄弟重叠。 */
	TEST_CHECK(resource_grant_derive(root, 0x2fc, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &rejected) == -EBUSY);
	/* 越过 ISA 端口空间：先命中"超出父范围"。 */
	TEST_CHECK(resource_grant_derive(root, 0x10000, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &rejected) == -ERANGE);
	/* 父范围内但形状不成立：零长度不是一段范围。 */
	TEST_CHECK(resource_grant_derive(root, 0x300, 0,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &rejected) == -EINVAL);
	/* 未知 kind / 零权利。 */
	TEST_CHECK(resource_grant_root_create(9, 0, 1, 1, &rejected) == -EINVAL);
	TEST_CHECK(resource_grant_derive(root, 0x300, 1, 0, &rejected) == -EINVAL);
	return true;
}

static bool derive_right_required_test(void) {
	resource_grant_table_reset();
	/* 根没有 DERIVE 权：子范围不能分出去。 */
	uint32_t root = make_pio_root(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK);
	uint32_t child = 0;
	TEST_CHECK(resource_grant_derive(root, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &child) == -EPERM);
	/* 派生出来的子可以带 DERIVE 继续分，但只能更窄。 */
	resource_grant_table_reset();
	root = make_pio_root(ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE);
	uint32_t mid = 0;
	TEST_CHECK(resource_grant_derive(root, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK
			| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE, &mid) == 0);
	uint32_t leaf = 0;
	TEST_CHECK(resource_grant_derive(mid, 0x2f8, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &leaf) == 0);
	/* 越出 mid 的范围就不行（0x2f8..0x300）。 */
	TEST_CHECK(resource_grant_derive(mid, 0x300, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &scratch) == -ERANGE);
	return true;
}

static bool irq_and_mmio_shape_test(void) {
	resource_grant_table_reset();
	uint32_t irq_root = 0;
	TEST_CHECK(resource_grant_root_create(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ, 0,
		RESOURCE_GRANT_ISA_IRQ_LIMIT,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_MASK
			| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE,
		&irq_root) == 0);
	uint32_t irq3 = 0;
	TEST_CHECK(resource_grant_derive(irq_root, 3, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ARM
			| ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ACK, &irq3) == 0);
	/* 一条 GSI 一项：长度 2 不是 IRQ grant。 */
	TEST_CHECK(resource_grant_derive(irq_root, 4, 2,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ARM, &scratch) == -EINVAL);
	/* 超出根覆盖的 GSI 空间。 */
	TEST_CHECK(resource_grant_derive(irq_root, RESOURCE_GRANT_ISA_IRQ_LIMIT, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ARM, &scratch) == -ERANGE);

	resource_grant_table_reset();
	uint32_t mmio_root = 0;
	TEST_CHECK(resource_grant_root_create(
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO, 0x100000,
		0x100000, ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP
			| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE,
		&mmio_root) == 0);
	uint32_t window = 0;
	TEST_CHECK(resource_grant_derive(mmio_root, 0x101000, 0x1000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &window) == 0);
	/* 未按页对齐的窗口不是 MMIO grant（形状错，不是越界）。 */
	TEST_CHECK(resource_grant_derive(mmio_root, 0x101800, 0x1000,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP, &scratch) == -EINVAL);
	return true;
}

static bool revoke_cascade_and_lease_test(void) {
	resource_grant_table_reset();
	uint32_t root = make_pio_root(ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE);
	uint32_t mid = 0, leaf = 0;
	TEST_CHECK(resource_grant_derive(root, 0x2f8, 8,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK
			| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE, &mid) == 0);
	TEST_CHECK(resource_grant_derive(mid, 0x2f8, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &leaf) == 0);

	/* 有占用时撤销必须失败：后置条件未满足，不能"看起来收回了"。 */
	TEST_CHECK(resource_grant_lease(leaf) == 0);
	TEST_CHECK(resource_grant_release(mid) == -EBUSY);
	TEST_CHECK(resource_grant_unlease(leaf) == 0);
	/* 释放后代后，父的撤销连带整棵子树。 */
	TEST_CHECK(resource_grant_release(mid) == 0);
	uint16_t kind = 0;
	TEST_CHECK(resource_grant_describe(leaf, &kind, NULL, NULL, NULL, NULL,
		NULL) == 0);
	TEST_CHECK(kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO);
	/* 已撤销的父不能再派生。 */
	TEST_CHECK(resource_grant_derive(mid, 0x2f8, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &scratch)
		== -EKEYREVOKED);
	/* 撤销根连带剩下的子树。 */
	TEST_CHECK(resource_grant_release(root) == 0);
	TEST_CHECK(resource_grant_lease(root) == -EKEYREVOKED);
	return true;
}

static bool injected_lease_blocks_revoke_test(void) {
	resource_grant_table_reset();
	uint32_t root = make_pio_root(ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE);
	uint32_t child = 0;
	TEST_CHECK(resource_grant_derive(root, 0x60, 1,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, &child) == 0);
	/* 注入的占用也必须让整棵树的撤销失败。 */
	TEST_CHECK(resource_grant_test_inject_lease(child) == 0);
	TEST_CHECK(resource_grant_release(root) == -EBUSY);
	TEST_CHECK(resource_grant_unlease(child) == 0);
	TEST_CHECK(resource_grant_release(root) == 0);
	return true;
}

bool resource_grant_test(void) {
	TEST_CHECK(pio_subset_reporting_test());
	TEST_CHECK(derive_right_required_test());
	TEST_CHECK(irq_and_mmio_shape_test());
	TEST_CHECK(revoke_cascade_and_lease_test());
	TEST_CHECK(injected_lease_blocks_revoke_test());
	resource_grant_table_reset();
	return true;
}
