#include <kernel/pio_lease.h>

#include <stdio.h>

#include "test.h"

#define CHECK(condition) do { \
	if(!(condition)) { \
		fprintf(stderr, "pio_lease_test: failed at line %d\n", __LINE__); \
		return false; \
	} \
} while(0)

static int owner_a;
static int owner_b;
static int owner_c;

bool pio_lease_test(void) {
	pio_lease_test_reset();

	/* 单范围授予，第二个 owner 重叠被拒。 */
	CHECK(pio_lease_acquire(0x2f8, 8, &owner_a) == 0);
	CHECK(pio_lease_acquire(0x2f8, 8, &owner_b) == -EEXIST);
	CHECK(pio_lease_acquire(0x2f8, 1, &owner_b) == -EEXIST);
	CHECK(pio_lease_acquire(0x2fc, 4, &owner_b) == -EEXIST);
	/* 紧邻但不重叠的范围可以授予。 */
	CHECK(pio_lease_acquire(0x300, 8, &owner_b) == 0);
	CHECK(pio_lease_acquire(0x2f0, 8, &owner_c) == 0);
	/* 同一 owner 重复申请同一段是幂等的。 */
	CHECK(pio_lease_acquire(0x2f8, 8, &owner_a) == 0);

	/* 释放只影响该 owner。 */
	pio_lease_release_owner(&owner_a);
	CHECK(!pio_lease_owner_holds(&owner_a));
	CHECK(pio_lease_owner_holds(&owner_b));
	CHECK(pio_lease_acquire(0x2f8, 8, &owner_c) == 0);
	pio_lease_test_reset();

	/*
	 * PS/2 形状：两个不连续单字节端口由同一个 owner 持有。
	 * 这验证的是"一个 claim 能占多段"，不是"相邻段可以合并"。
	 */
	CHECK(pio_lease_acquire(0x60, 1, &owner_a) == 0);
	CHECK(pio_lease_acquire(0x64, 1, &owner_a) == 0);
	CHECK(pio_lease_owner_holds(&owner_a));
	/* 另一个 owner 想拿中间那段，必须成功——0x61..0x63 不属于任何 claim。 */
	CHECK(pio_lease_acquire(0x61, 3, &owner_b) == 0);
	/* 但想拿已占用的单字节，必须失败。 */
	CHECK(pio_lease_acquire(0x60, 1, &owner_b) == -EEXIST);
	CHECK(pio_lease_acquire(0x64, 1, &owner_b) == -EEXIST);
	CHECK(pio_lease_acquire(0x60, 5, &owner_b) == -EEXIST);
	pio_lease_test_reset();

	/* 参数边界。 */
	CHECK(pio_lease_acquire(0x60, 0, &owner_a) == -EINVAL);
	CHECK(pio_lease_acquire(0x60, 1, NULL) == -EINVAL);
	CHECK(pio_lease_acquire(0xffff, 2, &owner_a) == -EINVAL);
	CHECK(pio_lease_acquire(0xffff, 1, &owner_a) == 0);
	pio_lease_test_reset();

	/* 容量耗尽返回 -ENOSPC，且不覆盖已有租约。 */
	for(size_t i = 0; i < PIO_LEASE_CAPACITY; i++)
		CHECK(pio_lease_acquire((uint16_t)(0x1000 + i * 4), 4, &owner_a) == 0);
	CHECK(pio_lease_acquire(0x8000, 4, &owner_b) == -ENOSPC);
	CHECK(pio_lease_owner_holds(&owner_a));
	pio_lease_release_owner(&owner_a);
	CHECK(pio_lease_acquire(0x8000, 4, &owner_b) == 0);
	pio_lease_test_reset();

	return true;
}
