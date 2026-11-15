#pragma once

#include <stdint.h>

/*
 * resource grant：硬件范围的使用权。
 *
 * 内核只认"范围"，不认设备。grant 的规则、派生与撤销后置条件见
 * `doc/roadmap/resource-grant-contract.md`；本头只冻结记录形状与号段。
 *
 * 三条不变量（实现和测试都必须守住）：
 *   1. 子范围 ⊆ 父范围，权利只能衰减；
 *   2. 同一父下同时活跃的子 grant 不能重叠；
 *   3. 撤销是带后置条件的转移：PIO 不得留下有效租约、IRQ 必须已 mask 且拆路、
 *      MMIO 必须已撤映射；撤父连带全部子，子持有者必须能观察到终止。
 */

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH UINT16_C(1)

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_DESCRIBE UINT64_C(0x7f000120)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_DERIVE UINT64_C(0x7f000121)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_RELEASE UINT64_C(0x7f000122)

/* grant 覆盖的资源类别。编号只增不改。 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO UINT16_C(1)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO UINT16_C(2)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ UINT16_C(3)

/* 权利按 kind 分派，不共用位空间；同一个数字在不同 kind 下含义不同。 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_WRITE (UINT64_C(1) << 1)

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_UNMAP (UINT64_C(1) << 1)

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ROUTE (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ARM (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_WAIT (UINT64_C(1) << 2)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_READ_DELIVERY (UINT64_C(1) << 3)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ACK (UINT64_C(1) << 4)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_MASK_OPERATION (UINT64_C(1) << 5)

/* 派生权单独一位：持有 range 不等于能把它分出去。 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_DERIVE (UINT64_C(1) << 62)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_CLOSE (UINT64_C(1) << 63)

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ \
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_WRITE)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP \
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_UNMAP)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ROUTE \
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ARM \
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_WAIT \
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_READ_DELIVERY \
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_ACK \
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_MASK_OPERATION)

/* 派生请求：从 parent 切出 [base, base+length)。 */
typedef struct zero_experimental_resource_grant_derive_request {
	uint32_t size;
	uint16_t epoch;
	uint16_t kind;
	uint64_t base;
	uint64_t length;
	uint64_t rights;
	uint32_t flags;
	uint32_t reserved0;
} zero_experimental_resource_grant_derive_request_t;

/* 描述：读回一个 grant 的当前形状。parent_identity 为 0 表示根 grant。 */
typedef struct zero_experimental_resource_grant_description {
	uint32_t size;
	uint16_t epoch;
	uint16_t kind;
	uint64_t base;
	uint64_t length;
	uint64_t rights;
	uint64_t parent_identity;
	uint64_t generation;
} zero_experimental_resource_grant_description_t;

/* 故障注入：撤销后置条件未满足时必须失败，而不是"看起来收回了"。 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_FAULT_REVOKE_LEGACY_LEAK (UINT64_C(1) << 0)

static_assert(sizeof(zero_experimental_resource_grant_derive_request_t) == 40,
	"derive request must stay 40 bytes");
static_assert(sizeof(zero_experimental_resource_grant_description_t) == 48,
	"grant description must stay 48 bytes");
