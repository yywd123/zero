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

#include <zero/abi.h>
#include <kernel/process.h>
#include <kernel/kobject.h>
#include <mm/pmem.h>
#include <utils/list.h>
#include <utils/lock.h>

/*
 * Host fixture capacity only; production object size is not capped by this.
 * Extents and seals use inline storage plus 4 KiB metadata chunks.
 */
#define MEMORY_OBJECT_MAX_PAGES 1024U
#define MEMORY_OBJECT_INLINE_EXTENTS 8U
#define MEMORY_OBJECT_INLINE_SEALS 64U

typedef struct memory_object_extent {
	page_t *head;
	size_t first_page;
	uint8_t order;
} memory_object_extent_t;

typedef struct memory_object_extent_chunk {
	struct memory_object_extent_chunk *next;
	size_t first_page;
	uint16_t count;
	uint16_t capacity;
	memory_object_extent_t extents[];
} memory_object_extent_chunk_t;

typedef struct memory_object_seal_chunk {
	struct memory_object_seal_chunk *next;
	size_t first_page;
	uint8_t seals[4096];
} memory_object_seal_chunk_t;

typedef struct memory_object {
	kobject_t object;                /* capability 强引用和公共类型 */
	size_t size;                    /* 逻辑大小 */
	size_t nr_pages;               /* 逻辑页数量 */
	memory_object_extent_t inline_extents[MEMORY_OBJECT_INLINE_EXTENTS];
	memory_object_extent_chunk_t *extent_chunks;
	size_t nr_extents;
	uint8_t inline_seals[MEMORY_OBJECT_INLINE_SEALS];
	memory_object_seal_chunk_t *seal_chunks;
	bool committed;                /* 是否已分配物理页 */
	bool committing;               /* 某个调用者正在锁外准备全部物理页 */
	/* 物理页配额记在谁头上；NULL = 由首次映射按页记（内核自建对象）。 */
	quota_account_t *charged_account;
	size_t charged_pages;
	size_t active_operations;      /* 已在线性化到 destroy 之前的公开操作 */
	ranked_spinlock_t lock;        /* 保护 commit、seal 和 mapping 状态 */
	list_node_t mappings;          /* memory_mapping_t::object_node 链表 */
} memory_object_t;

struct memory_slice;

/*
 * 创建 memory object：只分配对象结构和逻辑大小，不按 size 分配数据页或
 * per-page 元数据；数据页与 extent/seal 元数据在 commit 时按实际页数准备。
 * 返回: 0 成功,-EINVAL 参数无效,-ENOMEM 内存不足
 */
int memory_object_create(size_t size, memory_object_t **out_object);
/*
 * 把 object 的物理页记到 account 上（立即 charge，失败返回 charge 的错误码）。
 * 给"创建时就已知拥有者"的路径用（用户记忆对象）；此后映射不再为该 object charge，
 * release 时自动 debit。未调用过的对象保持旧形状：由第一次映射按页 charge。
 */
int memory_object_charge_account(memory_object_t *object,
		quota_account_t *account);
/*
 * 为 object 的每个页分配 buddy 物理 frame 并清零
 * 已 commit 的 object 不可重复 commit
 * 返回: 0 成功,-EINVAL 参数无效或已 commit,-EBUSY 正在 commit,
 *       -EOBJCLOSED object 已开始销毁,
 *       -ENOMEM 物理内存不足
 */
int memory_object_commit(memory_object_t *object);
/* 已 committed 对象按逻辑页号取物理页/seal；越界返回 NULL/0。 */
page_t *memory_object_page_at(const memory_object_t *object, size_t page_index);
uint8_t memory_object_seal_at(const memory_object_t *object, size_t page_index);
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
 *       -EOBJCLOSED object 已开始销毁,-ENOMEM mapping metadata 或页表分配失败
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
 * 普通入口内部保留 address-space operation reference
 * 返回: 0 成功,-EINVAL 参数、保护位无效或未映射,-EPERM 权限或 seal 不允许,
 *       -EOBJCLOSED object 已开始销毁
 */
int memory_object_protect_in(memory_object_t *object,
	address_space_t *address_space, uint32_t protections);
int memory_object_protect_range_in(memory_object_t *object,
	struct memory_slice *slice, address_space_t *address_space,
	uint32_t protections);
int memory_object_protect(memory_object_t *object, uint32_t protections);
/*
 * 取消当前映射物理页不被释放,可重新 map
 * 普通入口内部保留 address-space operation reference。
 * 注意：process finalizer 的 quiescent 拆解走 address_space_unmap_first_quiescent（按地址空间逐个拆，
 * 见 process_finalize_if_quiescent），不经过本文件的 object 视角入口 —— 不要再为本文件添加
 * "仅供 finalizer"的 object 视角 quiescent 入口，那个职责已由地址空间侧承担
 * 返回: 0 成功,-EINVAL 参数无效或未映射,-EPERM 地址空间正在退出,
 *       -EOBJCLOSED object 已开始销毁
 */
int memory_object_unmap_in(memory_object_t *object,
	address_space_t *address_space);
int memory_object_unmap_range_in(memory_object_t *object,
	struct memory_slice *slice, address_space_t *address_space);
int memory_object_unmap(memory_object_t *object);
/*
 * 为页范围设置 seal 标志seal 只能增加不能撤销
 * 返回: 0 成功,-EINVAL 参数或 seal 无效,-ERANGE 范围越界,-EBUSY 当前为 writable mapping,
 *       -EOBJCLOSED object 已开始销毁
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

#ifdef ZERO_HOST_TEST
/* 单线程 host 底层分配设施；不替换 transaction 或 refcount 算法。 */
typedef struct {
 size_t metadata_live, pages_live, page_allocations, page_frees, releases;
 size_t invalid_page_frees;
 uint32_t released_refs;
 bool released_closing, enabled;
} memory_object_host_test_stats_t;
/* 存活对象、metadata 或页集合非空时拒绝且保持设施状态。 */
int memory_object_host_test_begin(int metadata_failure, int page_failure, bool seal_failure);
void memory_object_host_test_end(void);
memory_object_host_test_stats_t memory_object_host_test_stats(void);
memory_object_t *memory_object_host_test_last_object(void);
#endif
