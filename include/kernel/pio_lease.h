#pragma once

#include <kernel/device_claim.h>

/*
 * Legacy port I/O 区间独占。
 *
 * MMIO 的重叠仲裁在 physical_resource_registry 里，因为它仲裁的是物理地址；
 * port I/O 不是物理内存，不能塞进同一张表。这里只做一件事：同一时刻一段
 * 端口范围只能有一个 device claim owner。
 *
 * 为什么需要它：两个 claim 同时拿到 0x60 时，谁先进中断谁先读，另一方会
 * 静默丢字节。这种错误在设备侧表现为"偶尔按键丢失"，几乎无法从用户态
 * 归因，所以必须在 Kernel 的授予点拒绝。
 */
#define PIO_LEASE_CAPACITY (DEVICE_CLAIM_MAX_TRANSACTIONS \
	* DEVICE_CLAIM_PROFILE_MAX_RESOURCES)

typedef struct pio_lease {
	bool occupied;
	uint16_t base;
	uint16_t length;
	const void *owner;
} pio_lease_t;

/*
 * 申请 [base, base+length) 的独占。成功返回 0；与已有租约重叠返回 -EEXIST；
 * 表满返回 -ENOSPC；参数非法返回 -EINVAL。owner 只用于释放时核对，不解释语义。
 */
int pio_lease_acquire(uint16_t base, uint16_t length, const void *owner);
/* 释放该 owner 持有的全部租约。未持有任何租约不是错误。 */
void pio_lease_release_owner(const void *owner);
/* 该 owner 是否仍持有至少一段租约。 */
bool pio_lease_owner_holds(const void *owner);
/* host 测试复位；生产路径不调用。 */
void pio_lease_test_reset(void);
