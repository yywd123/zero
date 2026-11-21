/*
 * MMIO grant 的映射表：把 grant 范围内的一段窗口映进持有者地址空间。
 *
 * 记账用引擎已有的 lease 计数：映射成功 lease+1，UNMAP 成功 lease-1。
 * 因此"有活映射时撤根 -EBUSY"不需要单独的闸门——release_tree 已经按 leases 判定，
 * 撤销成功也就必然意味着这段物理内存没人还能写。
 */
#ifndef KERNEL_RESOURCE_GRANT_MMIO_H
#define KERNEL_RESOURCE_GRANT_MMIO_H

#include <stdbool.h>
#include <stdint.h>

struct process;

#define RESOURCE_GRANT_MMIO_MAPPING_MAX 8

/* 纯形状校验（不碰地址空间）：host 可以先钉住这六条拒绝条件。 */
int resource_grant_mmio_shape_ok(uint64_t offset, uint64_t length,
		uintptr_t target, uint64_t protections, uint16_t flags);

/* grant 内 [offset, offset+length) → 调用者地址空间的 target。成功即持有一次 lease。 */
int resource_grant_mmio_map(struct process *process, uint32_t slot,
		uint64_t grant_base, uint64_t offset, uint64_t length,
		uintptr_t target, uint64_t protections, uint16_t flags);

/* 必须与某条活映射逐字段匹配；不匹配返回 -EINVAL（不做"尽力而为"的拆映射）。 */
int resource_grant_mmio_unmap(struct process *process, uint32_t slot,
		uintptr_t target, uint64_t length);

/* 撤销路径的兜底：lease 闸门已保证没有活映射，这里只处理异常残留。 */
void resource_grant_mmio_release_slot(uint32_t slot);

/* 诊断/撤销后置条件用：该 grant 上还有几条活映射。 */
uint32_t resource_grant_mmio_active(uint32_t slot);

#endif
