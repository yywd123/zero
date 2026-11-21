#pragma once

#include <stdint.h>

/*
 * resource grant：硬件范围的使用权。
 *
 * 内核只认"范围"，不认设备。grant 的规则、派生与撤销后置条件见
 * `doc/roadmap/resource-grant-contract.md`；本头只冻结记录形状与号段。
 *
 * 三条不变量（实现和测试都必须守住）：
 *   1. leaf 必须落在根空间内，权利只能衰减；
 *   2. 同一根空间下同时活跃的 leaf 不能重叠；
 *   3. 撤销是带后置条件的转移：PIO 不得留下有效租约、IRQ 必须已 mask 且拆路、
 *      MMIO 必须已撤映射；撤父连带全部子，子持有者必须能观察到终止。
 */

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH UINT16_C(1)

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_DESCRIBE UINT64_C(0x7f000e00)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_CREATE UINT64_C(0x7f000e01)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_RELEASE UINT64_C(0x7f000e02)
/*
 * ROOT_OPEN：production root 取一份根空间。闸门是内核自己认识的 root 身份，
 * 不是调用者声明的身份；每种 kind 只成功一次，重复调用返回 -EEXIST。
 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_ROOT_OPEN UINT64_C(0x7f000e03)
/*
 * INSTALL：spawner 把 grant 装进它创建、且持有 INSTALL 权的进程。
 * 这是 grant 进入另一个进程的唯一途径：不是转授，是"父进程往子进程装"。
 * 进程之间通过消息/endpoint 互相传递 grant 不被支持。
 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_INSTALL UINT64_C(0x7f000e04)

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

/*
 * 只有根空间能创建 leaf grant，因此没有"派生权"位：授权不是可转授的东西。
 * 需要再分一块给别人时，由 root 重新创建一份 leaf，而不是把已有 grant 拆开。
 *
 * 这是"暂时不做"而不是"设计上禁止"：触发条件与重开时的收窄形状写在
 * `doc/roadmap/resource-grant-contract.md` —— 只对 MMIO 恢复，并且必须同时补上
 * 转授链预算、级联撤销后置条件和 "-EBUSY 挡住撤销" 的终态。
 */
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

/* 创建请求：root 从自己的空间里取 [base, base+length) 给某个持有者。 */
typedef struct zero_experimental_resource_grant_create_request {
	/* 与 syscall_descriptor_header_t 同形：size/epoch/flags。 */
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;
	uint16_t kind;
	uint16_t reserved0;
	uint32_t reserved1;
	uint64_t base;
	uint64_t length;
	uint64_t rights;
} zero_experimental_resource_grant_create_request_t;

/*
 * 描述：读回一个 grant 的当前形状。
 *
 * `parent_slot` 是父 grant 在引擎表里的槽位（0 表示根 grant），**不是身份**：
 * 槽位会被复用，所以它不能说明"还是不是原来那个父"。要判身份得把父的
 * `generation` 一起比对，或者重新 create 一份。
 */
typedef struct zero_experimental_resource_grant_description {
	uint32_t size;
	uint16_t epoch;
	uint16_t kind;
	uint64_t base;
	uint64_t length;
	uint64_t rights;
	uint64_t parent_slot;
	uint64_t generation;
} zero_experimental_resource_grant_description_t;

/*
 * IRQ_WAIT：阻塞等一次投递。
 *
 * flags 只允许 NONBLOCK 一位（非阻塞时 deadline_ns 必须为 0）；deadline_ns 是
 * 单调时钟的绝对时间，UINT64_MAX 表示不设期限——与 claim 时代的取值约定一致。
 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_WAIT_NONBLOCK (UINT16_C(1) << 0)

typedef struct zero_experimental_resource_grant_irq_wait_request {
	/* 与 syscall_descriptor_header_t 同形：size/epoch/flags。 */
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;
	uint64_t deadline_ns;
	uint64_t reserved0; /* 必须为 0 */
} zero_experimental_resource_grant_irq_wait_request_t;

static_assert(sizeof(zero_experimental_resource_grant_irq_wait_request_t) == 24,
	"grant irq wait request must stay 24 bytes");

/*
 * IRQ 投递记录（grant 侧）：驱动判断"这次中断是不是我的、是不是最新一次"。
 * 与 claim 侧的记录相比去掉 delivery_identity/concurrency 字段：句柄本身已经
 * 标识了 grant，identity 是多余的；timeocode 也不给，避免填一个我们还没记账的值。
 */
typedef struct zero_experimental_resource_grant_irq_delivery {
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;      /* 必须为 0 */
	uint64_t sequence;   /* 与 IRQ_ACK 的 sequence 同源 */
	uint32_t gsi;        /* 内核路由后的 GSI */
	uint32_t coalesced;  /* 上次读取以来合并的投递次数 */
	uint64_t reserved0;  /* 必须为 0 */
} zero_experimental_resource_grant_irq_delivery_t;

static_assert(sizeof(zero_experimental_resource_grant_irq_delivery_t) == 32,
	"grant irq delivery must stay 32 bytes");

/*
 * MMIO_MAP / MMIO_UNMAP：把 grant 范围内的一段窗口映射进调用者的地址空间。
 *
 * 映射与 grant 一起受约束：有活映射时撤根返回 -EBUSY（映射按 lease 记账），
 * 所以撤销成功意味着"这段物理内存已经没人能写"。cache class 不在请求里：
 * 它来自 physical_resource_registry 对该范围记录的事实，驱动不能自报。
 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_MMIO_MAP UINT64_C(0x7f000e05)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_MMIO_UNMAP UINT64_C(0x7f000e06)

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_MAP_FIXED_NOREPLACE (UINT16_C(1) << 0)

#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_READ (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_WRITE (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_MASK \
	(ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_READ \
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_PROT_WRITE)

typedef struct zero_experimental_resource_grant_mmio_map_request {
	/* 与 syscall_descriptor_header_t 同形：size/epoch/flags。 */
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;   /* 只认 FIXED_NOREPLACE */
	uint64_t offset;  /* grant 内偏移，页对齐 */
	uint64_t length;  /* 页对齐，offset+length 不出 grant */
	uint64_t target_virtual_address; /* 页对齐 */
	uint64_t protections;            /* 必须含 READ */
} zero_experimental_resource_grant_mmio_map_request_t;

static_assert(sizeof(zero_experimental_resource_grant_mmio_map_request_t) == 40,
	"grant mmio map request must stay 40 bytes");

typedef struct zero_experimental_resource_grant_mmio_unmap_request {
	uint32_t size;
	uint16_t epoch;
	uint16_t reserved0;
	uint64_t target_virtual_address;
	uint64_t length;
	uint64_t reserved1;
} zero_experimental_resource_grant_mmio_unmap_request_t;

static_assert(sizeof(zero_experimental_resource_grant_mmio_unmap_request_t) == 32,
	"grant mmio unmap request must stay 32 bytes");

/* 故障注入：撤销后置条件未满足时必须失败，而不是"看起来收回了"。 */
#define ZERO_EXPERIMENTAL_RESOURCE_GRANT_FAULT_REVOKE_LEGACY_LEAK (UINT64_C(1) << 0)

static_assert(sizeof(zero_experimental_resource_grant_create_request_t) == 40,
	"create request must stay 40 bytes");
static_assert(sizeof(zero_experimental_resource_grant_description_t) == 48,
	"grant description must stay 48 bytes");
