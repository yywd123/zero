/*
 * Memory Object -- 用户态可操作的连续内存抽象
 *
 * 将物理页分配、地址空间映射、权限管理和 seal 封装在一起
 *
 * 关键区分:
 *   size       逻辑大小（可能大于已分配的物理页）
 *   nr_pages   commit 后分配的物理页数量
 *   committed  是否已为所有页分配物理 frame
 *   mappings   每个地址空间各自的映射记录和 strong reference
 *   lifetime   capability、mapping 和短期 operation 各自持有 strong reference
 *   seal       每页的永久限制标志,只能增加不能撤销
 *
 * 权限规则:
 *   当前 x86 实现要求所有 present mapping 都包含 READ
 *   W+X 始终被拒绝
 *   seal EXEC_FINAL 自动附带 NO_WRITE
 *   已处于 writable mapping 的 object 不能 seal NO_WRITE
 *
 * 详见 doc/learning/virtual-memory.md
 */
#pragma once

#include <kernel/process.h>
#include <kernel/kobject.h>
#include <mm/pmem.h>
#include <utils/list.h>
#include <utils/lock.h>

#define MEMORY_PROT_READ  BIT(0)   /* 可读 */
#define MEMORY_PROT_WRITE BIT(1)   /* 可写 */
#define MEMORY_PROT_EXEC  BIT(2)   /* 可执行 */

#define MEMORY_SEAL_NO_WRITE  BIT(0)      /* 该页不可写 */
#define MEMORY_SEAL_EXEC_FINAL BIT(1)     /* 该页可执行（自动附带 NO_WRITE） */

/* 用户态虚拟地址范围 */
#define USER_VADDR_MIN 0x0000000000010000ULL   /* 64 KiB null guard */
#define USER_VADDR_TOP USER_CANONICAL_TOP
#define USER_VADDR_MAX (USER_VADDR_TOP - MEM_2M)  /* 2 MiB top guard */

typedef struct memory_object {
	kobject_t object;                /* capability 强引用和公共类型 */
	size_t size;                    /* 逻辑大小 */
	size_t nr_pages;               /* 物理页数量 */
	page_t **pages;                /* 物理页列表（commit 后有效） */
	uint8_t *page_seals;           /* 每页 seal 标志（只能增加） */
	bool committed;                /* 是否已分配物理页 */
	bool committing;               /* 某个调用者正在锁外准备全部物理页 */
	size_t active_operations;      /* 已在线性化到 destroy 之前的公开操作 */
	ranked_spinlock_t lock;        /* 保护 commit、seal 和 mapping 状态 */
	list_node_t mappings;          /* memory_mapping_t::object_node 链表 */
} memory_object_t;

struct memory_slice;

/*
 * 检查数值范围是否在用户态虚拟地址空间内
 * 不检查页映射或权限
 */
bool user_vaddr_range_allowed(uintptr_t vaddr, size_t size);
/*
 * 创建 memory object,分配 metadata 但不分配物理页
 * 当前 metadata 受 KMALLOC_MAX_OBJECT_SIZE 限制，64-bit 构建最多 128 页（512 KiB）。
 * 返回: 0 成功,-EINVAL 参数无效,-E2BIG 超过当前 metadata 上限,-ENOMEM 内存不足
 */
int memory_object_create(size_t size, memory_object_t **out_object);
/*
 * 为 object 的每个页分配 buddy 物理 frame 并清零
 * 已 commit 的 object 不可重复 commit
 * 返回: 0 成功,-EINVAL 参数无效或已 commit,-EBUSY 正在 commit,
 *       -EPIPE object 已开始销毁,
 *       -ENOMEM 物理内存不足
 */
int memory_object_commit(memory_object_t *object);
/*
 * 取得一个已 committed 页范围的只读 operation guard。
 * offset/length 必须页对齐且 length 非零，范围按 logical size 检查；
 * protections 同时检查 READ、W^X 和该范围内的 page seals。
 * 成功后必须调用 memory_object_range_release()。
 */
int memory_object_range_acquire(memory_object_t *object, size_t offset,
	size_t length, uint32_t protections);
void memory_object_range_release(memory_object_t *object);
/* Caller must hold object->lock; exposed for internal composition/tests only. */
int memory_object_range_validate_locked(memory_object_t *object, size_t offset,
	size_t length, uint32_t protections);
/*
 * 将 object 的物理页映射到指定虚拟地址（使用 paging_map_noreplace）
 * 同一 object 可映射到多个 address space，但每个 address space 最多一次
 * 函数内部保留 address-space operation reference，直至所有 TLB flush 完成
 * 返回: 0 成功,-EINVAL 参数或保护位无效,-EPERM 地址空间正在退出或权限不允许,
 *       -EFAULT 地址或状态不合法,-EBUSY 该地址空间已映射,-EEXIST 地址已占用,
 *       -EPIPE object 已开始销毁,-ENOMEM mapping metadata 或页表分配失败
 */
int memory_object_map_fixed(address_space_t *address_space,
	memory_object_t *object, uintptr_t vaddr, uint32_t protections);
/* Internal fixed-range path used by immutable memory slices. */
int memory_object_map_range_fixed(address_space_t *address_space,
	memory_object_t *object, struct memory_slice *slice,
	size_t parent_offset, size_t page_count, uintptr_t vaddr,
	uint32_t protections);
/*
 * 修改已映射 object 的权限会检查 seal 约束
 * 普通入口内部保留 address-space operation reference；QUIESCENT finalizer 不使用此入口
 * 返回: 0 成功,-EINVAL 参数、保护位无效或未映射,-EPERM 权限或 seal 不允许,
 *       -EPIPE object 已开始销毁
 */
int memory_object_protect_in(memory_object_t *object,
	address_space_t *address_space, uint32_t protections);
int memory_object_protect_range_in(memory_object_t *object,
	struct memory_slice *slice, address_space_t *address_space,
	uint32_t protections);
int memory_object_protect(memory_object_t *object, uint32_t protections);
/*
 * 取消当前映射物理页不被释放,可重新 map
 * 普通入口内部保留 address-space operation reference；quiescent 入口仅供 finalizer
 * 返回: 0 成功,-EINVAL 参数无效或未映射,-EPERM 地址空间正在退出,
 *       -EPIPE object 已开始销毁
 */
int memory_object_unmap_in(memory_object_t *object,
	address_space_t *address_space);
int memory_object_unmap_range_in(memory_object_t *object,
	struct memory_slice *slice, address_space_t *address_space);
int memory_object_unmap_in_quiescent(memory_object_t *object,
	address_space_t *address_space);
int memory_object_unmap(memory_object_t *object);
/* 取消 process 地址空间中的一个 mapping；没有 mapping 时返回 -ENOENT。 */
int memory_object_unmap_address_space_first(address_space_t *address_space);
/* 仅供已 QUIESCENT address space 的唯一 finalizer 批量摘除 mapping。 */
int memory_object_unmap_address_space_first_quiescent(
	address_space_t *address_space);
/*
 * 为页范围设置 seal 标志seal 只能增加不能撤销
 * 返回: 0 成功,-EINVAL 参数或 seal 无效,-ERANGE 范围越界,-EBUSY 当前为 writable mapping,
 *       -EPIPE object 已开始销毁
 */
int memory_object_seal_range(memory_object_t *object, size_t offset,
	size_t length, uint8_t seals);
/*
 * 便捷函数: 将整个 object 标记为可执行并禁止写入
 */
int memory_object_seal_executable(memory_object_t *object);
/*
 * 销毁 creator 持有的 memory object，释放该初始 reference。
 * 仅允许在未映射、无 commit 事务且无公开 operation 时开始 closing。
 * capability 或 mapping 依然持有 reference 时，物理析构延迟到最后一个引用释放。
 * 返回: 0 成功,-EINVAL 参数无效,-EBUSY 仍有 mapping 或 operation
 */
int memory_object_destroy(memory_object_t *object);
