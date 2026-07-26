/*
 * Per-process capability table。
 *
 * 用户 handle 只包含 slot 和 generation。对象类型、rights 和 flags
 * 始终从内核 table entry 读取，不能相信用户提供的位。
 *
 * 当前表由固定 root 和按需分配的 leaf 组成。32-bit slot 是 handle ABI，
 * 当前实现只开放 CAP_TABLE_MAX_SLOTS 个 slot，后续可替换内部层级而不改变 handle。
 * quota 限制 OCCUPIED entry 数量，不表示会预先分配同等数量的 leaf。
 *
 * slot 状态：
 *   FREE      当前无 capability，可以使用下一 generation 再次分配。
 *   OCCUPIED  entry 指向 derivation node，并保存当前位置的 rights 和 flags。
 *   RETIRED   generation 已耗尽，process 生命周期内永久停止复用。
 *
 * 并发与引用规则：
 *   table->lock 保护 leaf 安装、entry 状态、generation 和 quota 计数。
 *   lookup 成功会返回 operation strong reference，调用者必须 kobject_put()。
 *   destroy 会先关闭 accepting gate；之后的新安装事务返回 -EPIPE。
 *
 * 详见 doc/learning/capability-and-kobject.md
 */
#pragma once

#include <kernel/kobject.h>
#include <utils/lock.h>
#include <utils/list.h>

#define CAP_HANDLE_INVALID 0
#define CAP_SLOT_INVALID 0
#define CAP_GENERATION_INVALID 0
#define CAP_GENERATION_MAX INT32_MAX

#define CAP_TABLE_LEAF_BITS 4
#define CAP_TABLE_LEAF_ENTRIES (1U << CAP_TABLE_LEAF_BITS)
#define CAP_TABLE_ROOT_ENTRIES 64
#define CAP_TABLE_MAX_SLOTS \
	(CAP_TABLE_ROOT_ENTRIES * CAP_TABLE_LEAF_ENTRIES)
#define CAP_TABLE_DEFAULT_QUOTA 256
#define CAP_DERIVATION_MAX_DEPTH 64
#define CAP_AUTHORITY_MAX_NODES 256
#define CAP_BATCH_MAX_ATTACHMENTS 8

#define CAP_RIGHT_MEMORY_MAP     BIT(0)
#define CAP_RIGHT_MEMORY_PROTECT BIT(1)
#define CAP_RIGHT_MEMORY_SEAL    BIT(2)
#define CAP_RIGHT_DUPLICATE      BIT(3)
#define CAP_RIGHT_TRANSFER       BIT(4)
#define CAP_RIGHT_CLOSE          BIT(5)
#define CAP_RIGHT_REVOKE         BIT(6)
#define CAP_RIGHT_MEMORY_CREATE_SLICE BIT(7)
#define CAP_RIGHT_PROCESS_CREATE_THREAD BIT(16)
#define CAP_RIGHT_PROCESS_MAP_MEMORY    BIT(17)
/* Bit 18 and the historical PROCESS_START syscall number are reserved. */
#define CAP_RIGHT_PROCESS_START_RESERVED BIT(18)
#define CAP_RIGHT_PROCESS_TERMINATE     BIT(19)
#define CAP_RIGHT_PROCESS_INSPECT       BIT(20)
#define CAP_RIGHT_PROCESS_INSTALL_CAPABILITY BIT(21)
#define CAP_RIGHT_PROCESS_ALL \
	(CAP_RIGHT_PROCESS_CREATE_THREAD | CAP_RIGHT_PROCESS_MAP_MEMORY \
		| CAP_RIGHT_PROCESS_TERMINATE \
		| CAP_RIGHT_PROCESS_INSPECT | CAP_RIGHT_PROCESS_INSTALL_CAPABILITY \
		| CAP_RIGHT_DUPLICATE \
		| CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE)

#define CAP_RIGHT_THREAD_START      BIT(24)
#define CAP_RIGHT_THREAD_SUSPEND    BIT(25)
#define CAP_RIGHT_THREAD_TERMINATE  BIT(26)
#define CAP_RIGHT_THREAD_INSPECT    BIT(27)
#define CAP_RIGHT_THREAD_ALL \
	(CAP_RIGHT_THREAD_START | CAP_RIGHT_THREAD_SUSPEND \
		| CAP_RIGHT_THREAD_TERMINATE | CAP_RIGHT_THREAD_INSPECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_MEMORY_OBJECT_ALL \
	(CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT | CAP_RIGHT_MEMORY_SEAL \
		| CAP_RIGHT_MEMORY_CREATE_SLICE \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_MEMORY_SLICE_ALL \
	(CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_PROTECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define CAP_RIGHT_ENDPOINT_SEND     BIT(32)
#define CAP_RIGHT_ENDPOINT_RECEIVE  BIT(33)
#define CAP_RIGHT_ENDPOINT_SHUTDOWN BIT(34)
#define CAP_RIGHT_ENDPOINT_INSPECT  BIT(35)
#define CAP_RIGHT_ENDPOINT_ALL \
	(CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_RECEIVE \
		| CAP_RIGHT_ENDPOINT_SHUTDOWN | CAP_RIGHT_ENDPOINT_INSPECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define CAP_RIGHT_WAIT_BIND   BIT(36)
#define CAP_RIGHT_WAIT_CANCEL BIT(37)
#define CAP_RIGHT_WAIT_TOKEN_ALL \
	(CAP_RIGHT_WAIT_BIND | CAP_RIGHT_WAIT_CANCEL \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define CAP_RIGHT_PROCESS_WAIT BIT(38)
#define CAP_RIGHT_RESOURCE_DOMAIN_CREATE_CHILD BIT(39)
#define CAP_RIGHT_RESOURCE_DOMAIN_CREATE_PROCESS BIT(40)
#define CAP_RIGHT_RESOURCE_DOMAIN_CREATE_ENDPOINT BIT(41)
#define CAP_RIGHT_PROCESS_BIND_LIFETIME BIT(42)
#define CAP_RIGHT_RESOURCE_DOMAIN_ALL \
	(CAP_RIGHT_RESOURCE_DOMAIN_CREATE_CHILD \
		| CAP_RIGHT_RESOURCE_DOMAIN_CREATE_PROCESS \
		| CAP_RIGHT_RESOURCE_DOMAIN_CREATE_ENDPOINT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#undef CAP_RIGHT_PROCESS_ALL
#define CAP_RIGHT_PROCESS_ALL \
	(CAP_RIGHT_PROCESS_CREATE_THREAD | CAP_RIGHT_PROCESS_MAP_MEMORY \
		| CAP_RIGHT_PROCESS_TERMINATE | CAP_RIGHT_PROCESS_INSPECT \
		| CAP_RIGHT_PROCESS_INSTALL_CAPABILITY | CAP_RIGHT_PROCESS_WAIT \
		| CAP_RIGHT_PROCESS_BIND_LIFETIME | CAP_RIGHT_DUPLICATE \
		| CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE)

static_assert(CAP_RIGHT_PROCESS_WAIT == BIT(38));

/* Phase 2 compatibility name for the ordinary memory-object mask. */
#define CAP_RIGHT_MEMORY_ALL CAP_RIGHT_MEMORY_OBJECT_ALL

#define CAP_ENTRY_TRANSFERABLE BIT(0)
#define CAP_ENTRY_DELEGATABLE  BIT(1)
#define CAP_ENTRY_REVOCABLE    BIT(2)
#define CAP_ENTRY_FLAGS_MASK \
	(CAP_ENTRY_TRANSFERABLE | CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE)

typedef uint64_t cap_handle_t;

struct capability_node;

typedef enum {
	CAP_SLOT_FREE,
	CAP_SLOT_OCCUPIED,
	CAP_SLOT_RESERVED,
	CAP_SLOT_RETIRED,
} cap_slot_state_t;

typedef struct capability_entry {
	kobject_t *object;
	uint64_t rights;
	uint32_t generation;
	uint32_t flags;
	cap_slot_state_t state;
	struct capability_node *derivation;
	int32_t last_detach_error;
} capability_entry_t;

typedef struct capability_leaf {
	capability_entry_t entries[CAP_TABLE_LEAF_ENTRIES];
} capability_leaf_t;

typedef struct capability_table {
	ranked_spinlock_t lock;
	capability_leaf_t *leaves[CAP_TABLE_ROOT_ENTRIES];
	uint32_t occupied;
	uint32_t quota;
	uint32_t allocation_hint;
	bool accepting; /* false 后不再允许 reserve 新 slot */
	struct resource_account *resource_account;
	size_t resource_category;
} capability_table_t;

typedef enum {
	CAP_BATCH_COPY = 1,
	CAP_BATCH_MOVE = 2,
} capability_batch_mode_t;

typedef struct capability_batch_item {
	cap_handle_t source;
	uint64_t rights;
	uint32_t flags;
	capability_batch_mode_t mode;
} capability_batch_item_t;

/*
 * Stable object authority reference plus a non-reused derivation-tree
 * incarnation. It keeps the object alive, not a table slot or node location.
 */
typedef struct capability_authority_ref {
	kobject_t *object;
	uint64_t incarnation;
} capability_authority_ref_t;

typedef void (*capability_dependency_wake_t)(void *context, int error);

typedef enum {
	CAPABILITY_DEPENDENCY_ALL_DETACHES,
	CAPABILITY_DEPENDENCY_REVOKE_ONLY,
} capability_dependency_mode_t;

typedef struct capability_dependency {
	list_node_t node;
	uintptr_t authority_node;
	capability_table_t *table;
	cap_handle_t handle;
	capability_authority_ref_t authority;
	capability_dependency_wake_t wake;
	void *wake_context;
	volatile uint32_t readers;
	volatile int32_t terminal_error;
	capability_dependency_mode_t mode;
	bool attached;
} capability_dependency_t;

typedef enum {
	CAP_BATCH_TRANSACTION_EMPTY,
	CAP_BATCH_TRANSACTION_PREPARED,
	CAP_BATCH_TRANSACTION_ESCROW,
	CAP_BATCH_TRANSACTION_CLOSED,
} capability_batch_transaction_state_t;

typedef struct capability_batch_record {
	capability_batch_item_t item;
	capability_authority_ref_t authority;
	struct capability_node *source_node;
	struct capability_node *allocated_node;
	struct capability_node *escrow_node;
} capability_batch_record_t;

struct capability_batch_receive;

/* The address of a transaction must remain stable while its state is ESCROW. */
typedef struct capability_batch_transaction {
	capability_table_t *source_table;
	struct resource_account *move_source_account;
	size_t move_resource_category;
	uint32_t move_count;
	uint32_t count;
	capability_batch_transaction_state_t state;
	bool receive_reserved;
	struct capability_batch_receive *active_receive;
	capability_batch_record_t records[CAP_BATCH_MAX_ATTACHMENTS];
} capability_batch_transaction_t;

typedef enum {
	CAP_BATCH_RECEIVE_EMPTY,
	CAP_BATCH_RECEIVE_RESERVED,
	CAP_BATCH_RECEIVE_CLOSED,
} capability_batch_receive_state_t;

typedef struct capability_batch_receive {
	capability_batch_transaction_t *transaction;
	capability_table_t *target_table;
	uint32_t count;
	capability_batch_receive_state_t state;
	cap_handle_t handles[CAP_BATCH_MAX_ATTACHMENTS];
} capability_batch_receive_t;

/* Called exactly at commit while capability locks are held; it must not fail. */
typedef void (*capability_batch_publish_t)(void *context);

static inline uint32_t cap_handle_slot(cap_handle_t handle) {
	return (uint32_t)handle;
}

static inline uint32_t cap_handle_generation(cap_handle_t handle) {
	return (uint32_t)(handle >> 32);
}

static inline cap_handle_t cap_handle_make(uint32_t slot,
	uint32_t generation) {
	if(slot == CAP_SLOT_INVALID || generation == CAP_GENERATION_INVALID
			|| generation > CAP_GENERATION_MAX)
		return CAP_HANDLE_INVALID;
	return ((uint64_t)generation << 32) | slot;
}

void capability_table_init(capability_table_t *table, uint32_t quota);
void capability_table_bind_resource_account(capability_table_t *table,
	struct resource_account *account, size_t category);
/*
 * 关闭新 slot reserve；已经安装的 entry 和已经取得的 operation reference 保持有效。
 * 返回后，所有尚未提交的 install/derive/move 都会失败为 -EPIPE。
 */
void capability_table_stop_accepting(capability_table_t *table);
/*
 * 关闭全部 entry 并释放其 object reference。与已进入的
 * lookup/close/derive/move/revoke 由 derivation lock + table lock 排序；
 * 已返回的 operation reference 不再访问 table，可继续完成。调用者仍必须
 * 保证 table 所在内存在所有可能调用者离开 API 前存活。
 * destroy 后安装稳定返回 -EPIPE，旧 handle 不再命中 entry。
 */
void capability_table_destroy(capability_table_t *table);

/* 安装新 entry。成功后 derivation node 持有独立 object reference。 */
int capability_install(capability_table_t *table, kobject_t *object,
	uint64_t rights, uint32_t flags, cap_handle_t *out_handle);
/*
 * 验证 generation、type、rights，并与 closing 原子排序后取得 LIVE operation
 * reference。closing 发布后开始的新 lookup 返回 -EPIPE。
 * 成功后 *out_object 必须由调用者 kobject_put()。
 */
int capability_lookup(capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	kobject_t **out_object);
/* Lookup plus atomic validation that requested child flags only attenuate. */
int capability_lookup_attenuated(capability_table_t *table,
	cap_handle_t handle, kobject_type_t expected_type,
	uint64_t required_rights, uint32_t requested_flags,
	kobject_t **out_object);
/* inspect/wait 使用：允许 DEAD lifecycle，具体操作仍必须验证对象 state。 */
int capability_lookup_inspect(capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	kobject_t **out_object);
/* 关闭当前 entry；已经取得 operation reference 的操作仍可安全完成。 */
int capability_close(capability_table_t *table, cap_handle_t handle);
/* 在同一 table 中创建 rights/flags 只能衰减的新 entry。 */
int capability_duplicate(capability_table_t *table, cap_handle_t source,
	uint64_t rights, uint32_t flags, cap_handle_t *out_handle);
/* 跨 table 创建 source 的 child capability，source 保持有效。 */
int capability_derive(capability_table_t *source_table, cap_handle_t source,
	capability_table_t *target_table, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle);
/*
 * 跨 table 原子移动 capability。目标预留失败时 source 保持有效；
 * 成功时同一 derivation node 从 source entry 移动到 target entry。
 */
int capability_move(capability_table_t *source_table, cap_handle_t source,
	capability_table_t *target_table, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle);
/* 撤销当前 node 及全部 descendants；ancestor 和 sibling 不受影响。 */
int capability_revoke(capability_table_t *table, cap_handle_t handle);

int capability_authority_ref_acquire(capability_table_t *table,
	cap_handle_t handle, capability_authority_ref_t *out_ref);
void capability_authority_ref_release(capability_authority_ref_t *ref);
void capability_dependency_init(capability_dependency_t *dependency);
int capability_dependency_attach(capability_table_t *table,
	cap_handle_t handle, const capability_authority_ref_t *authority,
	capability_dependency_wake_t wake, void *wake_context,
	capability_dependency_t *dependency);
/* REVOKE_ONLY follows a moved node and ignores close/destroy/MOVE detaches. */
int capability_dependency_attach_mode(capability_table_t *table,
	cap_handle_t handle, const capability_authority_ref_t *authority,
	capability_dependency_mode_t mode, capability_dependency_wake_t wake,
	void *wake_context, capability_dependency_t *dependency);
void capability_dependency_detach(capability_dependency_t *dependency);
int capability_dependency_error(const capability_dependency_t *dependency);
int capability_authority_validate_frozen(capability_table_t *table,
	cap_handle_t handle, const capability_authority_ref_t *authority);

/*
 * V1 accepts only MEMORY_SLICE sources. Prepare validates and retains stable
 * authority references but does not alter source entries or derivation links.
 */
int capability_batch_prepare(capability_table_t *source_table,
	const capability_batch_item_t *items, uint32_t count,
	capability_batch_transaction_t *transaction);
void capability_batch_abort(capability_batch_transaction_t *transaction);
/* Relocate a PREPARED transaction before escrow nodes retain its address. */
int capability_batch_take_prepared(capability_batch_transaction_t *destination,
	capability_batch_transaction_t *source);
/*
 * COPY children and MOVE nodes become ESCROW atomically with publish().
 * A caller integrating an endpoint should hold its lower-ranked queue lock
 * before entering this function; publish must only publish pre-reserved state.
 */
int capability_batch_commit_send(capability_batch_transaction_t *transaction,
	capability_batch_publish_t publish, void *context);

/* Reserve target slots and expose their future handles; lookup cannot observe them. */
int capability_batch_receive_prepare(capability_batch_transaction_t *transaction,
	capability_table_t *target_table, capability_batch_receive_t *receive,
	cap_handle_t out_handles[CAP_BATCH_MAX_ATTACHMENTS]);
void capability_batch_receive_abort(capability_batch_receive_t *receive);
/* Atomically install every escrow node, then invoke the non-failing callback. */
int capability_batch_receive_commit(capability_batch_receive_t *receive,
	capability_batch_publish_t publish, void *context);
/* Close every remaining escrow authority, with close-like descendant semantics. */
void capability_batch_discard(capability_batch_transaction_t *transaction);

#ifdef ZERO_HOST_TEST
typedef struct capability_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
	void (*lock)(void);
	void (*unlock)(void);
} capability_test_backend_t;
void capability_set_test_backend(const capability_test_backend_t *backend);
#endif
