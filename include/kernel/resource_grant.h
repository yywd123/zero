#pragma once

#include <stdint.h>

/*
 * resource grant 的规则引擎（内核内部，尚无 capability/boot 接线）。
 *
 * 这是 grant 语义的唯一实现点：子集、权利衰减、同父不重叠、形状良构、
 * 撤销的级联与后置条件。上层（capability、pio_lease、IRQ route）只负责
 * 把"谁在用这段范围"记进 leases 计数，不要在这里重复判断语义。
 *
 * 与公共记录的关系：`zero_experimental_resource_grant_description_t` 是
 * 用户态看到的形状，本表是它的内核侧真相。
 */

#define RESOURCE_GRANT_CAPACITY 64
#define RESOURCE_GRANT_NO_PARENT 0xFFFFU
#define RESOURCE_GRANT_ISA_IRQ_LIMIT 32U
#define RESOURCE_GRANT_MMIO_PAGE_SIZE 4096U

#define RESOURCE_GRANT_STATE_FREE 0U
#define RESOURCE_GRANT_STATE_ACTIVE 1U
#define RESOURCE_GRANT_STATE_RELEASED 2U

typedef struct resource_grant {
	uint16_t state;
	uint16_t kind;
	uint16_t parent; /* 父 grant 下标；根为 RESOURCE_GRANT_NO_PARENT */
	uint16_t reserved;
	uint64_t base;
	uint64_t length;
	uint64_t rights;
	uint64_t generation;
	/* 已生效的占用数：非零时撤销必须失败，不能"看起来收回了"。 */
	uint32_t leases;
	uint32_t fault_flags;
} resource_grant_t;

void resource_grant_table_reset(void);

/*
 * 根空间：由启动路径一次性建立（PIO/IRQ/MMIO 各一段），没有父。
 * 权利必须落在该 kind 的掩码内；形状必须良构。
 */
int resource_grant_root_create(uint16_t kind, uint64_t base, uint64_t length,
		uint64_t rights, uint32_t *out_index);

/*
 * 从根空间创建 leaf：子集、权利衰减、同根不重叠、形状良构。
 * 只允许 depth 1——leaf 不能再创建 leaf（没有转授链）；需要再分一块时由 root 再来一次。
 */
int resource_grant_create(uint32_t space, uint64_t base, uint64_t length,
		uint64_t rights, uint32_t *out_index);

/* 上层登记/注销"这段范围正在被用"（PIO 租约、IRQ route、MMIO 映射）。 */
/*
 * 最后一个 cap 关闭时撤销仍然失败（还有 lease 未清）——这时范围既没有持有者也没有
 * 可再调用的句柄。不能静默丢掉：计一次 orphan，让"顺序写错"变成可观测的数字。
 */
void resource_grant_release_or_orphan(uint32_t index);
uint32_t resource_grant_orphan_count(void);

int resource_grant_lease(uint32_t index);
int resource_grant_unlease(uint32_t index);

/*
 * 撤销：撤 leaf 本身；撤根空间时连带它的全部 leaf（深度固定 2）。
 * 任意被撤对象 leases 非零时返回 -EBUSY（后置条件未满足）。
 */
int resource_grant_release(uint32_t index);

/*
 * 句柄里记的 (slot, generation) 是否仍指向同一个 grant。
 * slot 会被复用，所以只比 slot 不够；generation 在建立与撤销时递增。
 */
bool resource_grant_generation_valid(uint32_t slot, uint64_t generation);

/* 读回形状；用于 describe syscall 与测试。 */
int resource_grant_describe(uint32_t index, uint16_t *kind, uint64_t *base,
		uint64_t *length, uint64_t *rights, uint64_t *parent_identity,
		uint64_t *generation);

/* host 测试注入：让某个 grant 的撤销后置条件失败，验证它不是空转。 */
int resource_grant_test_inject_lease(uint32_t index);
