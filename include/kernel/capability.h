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
 *   RESERVED  batch receive预留，记录receive owner和是否已charge quota。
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

#include <zero/abi.h>
#include <zero/experimental/construction.h>
#include <kernel/kobject.h>
#include <kernel/resource_account.h>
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
#define CAP_PUBLICATION_MAX_TABLES 2
#define CAP_PUBLICATION_MAX_INSTALLS 16
#define CAP_PUBLICATION_MAX_RESERVATIONS 16

static_assert(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT == BIT(38));

typedef uint64_t cap_handle_t;

struct capability_node;
struct capability_batch_receive;
struct capability_publication_reservation_set;

typedef enum {
	CAP_RESERVATION_NONE,
	CAP_RESERVATION_IPC_RECEIVE,
	CAP_RESERVATION_PUBLICATION_TRANSACTION,
	CAP_RESERVATION_PUBLICATION_SET,
} capability_reservation_kind_t;

typedef enum {
	CAP_SLOT_FREE,
	CAP_SLOT_OCCUPIED,
	CAP_SLOT_RESERVED,
	CAP_SLOT_TOMBSTONE,
	CAP_SLOT_RETIRED,
} cap_slot_state_t;

typedef struct capability_entry {
	kobject_t *object;
	uint64_t rights;
	uint32_t generation;
	uint32_t flags;
	cap_slot_state_t state;
	struct capability_node *derivation;
	void *reserved_owner;
	capability_reservation_kind_t reservation_kind;
	uint8_t reserved_index;
	bool reservation_charged;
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

/*
 * A consumed table entry. The operation reference and detached derivation
 * ownership remain valid until capability_detach_release().
 */
typedef struct capability_detach {
	kobject_t *object;
	uintptr_t derivation;
} capability_detach_t;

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
	CAP_BATCH_TRANSACTION_COMMITTING,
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
	resource_account_transfer_ticket_t move_transfer;
	uint32_t count;
	capability_batch_receive_state_t state;
	cap_handle_t handles[CAP_BATCH_MAX_ATTACHMENTS];
} capability_batch_receive_t;

/* Called exactly at commit while capability locks are held; it must not fail. */
typedef void (*capability_batch_publish_t)(void *context);
/* Runs under capability locks after final validation and before mutation. */
typedef int (*capability_precommit_t)(void *context);

typedef uint64_t capability_publication_tag_t;
typedef void (*capability_publication_terminal_t)(void *context, int error);

typedef enum {
	CAP_PUBLICATION_RESERVATION_EMPTY,
	CAP_PUBLICATION_RESERVATION_BUILDING,
	CAP_PUBLICATION_RESERVATION_PREPARED,
	CAP_PUBLICATION_RESERVATION_ADOPTING,
	CAP_PUBLICATION_RESERVATION_ADOPTED,
	CAP_PUBLICATION_RESERVATION_ABORTED,
} capability_publication_reservation_state_t;

typedef struct capability_publication_reservation {
	capability_table_t *table;
	cap_handle_t handle;
	capability_publication_tag_t tag;
} capability_publication_reservation_t;

/* Its address remains stable until state is ADOPTED or ABORTED. */
typedef struct capability_publication_reservation_set {
	capability_publication_reservation_state_t state;
	uint32_t count;
	int terminal_error;
	struct capability_publication_transaction *owner;
	capability_publication_terminal_t terminal;
	void *terminal_context;
	capability_publication_reservation_t
		reservations[CAP_PUBLICATION_MAX_RESERVATIONS];
} capability_publication_reservation_set_t;

typedef enum {
	CAP_PUBLICATION_EMPTY,
	CAP_PUBLICATION_BUILDING,
	CAP_PUBLICATION_PREPARED,
	CAP_PUBLICATION_ADMITTED,
	CAP_PUBLICATION_COMMITTING,
	CAP_PUBLICATION_COMMITTED,
	CAP_PUBLICATION_ABORTED,
} capability_publication_state_t;

typedef struct capability_publication_install {
	capability_table_t *table;
	kobject_t *object;
	uint64_t rights;
	uint32_t flags;
	cap_handle_t handle;
	capability_publication_tag_t adopted_tag;
	bool adopted;
	struct capability_node *prepared_root;
	capability_dependency_t *dependency;
	capability_dependency_wake_t dependency_wake;
	void *dependency_wake_context;
} capability_publication_install_t;

typedef struct capability_publication_consume {
	capability_table_t *table;
	cap_handle_t handle;
	kobject_type_t expected_type;
	uint64_t required_rights;
	capability_authority_ref_t authority;
	uintptr_t expected_derivation;
	struct capability_node *admitted_node;
	bool present;
	bool authority_retained;
} capability_publication_consume_t;

typedef struct capability_publication_transaction {
	capability_publication_state_t state;
	uint32_t install_count;
	uint32_t future_count;
	capability_publication_install_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	capability_publication_consume_t consume;
	capability_publication_reservation_set_t *adopted_set;
	capability_publication_reservation_set_t *future_set;
	capability_table_t *future_tables[CAP_PUBLICATION_MAX_RESERVATIONS];
	capability_publication_tag_t future_tags[CAP_PUBLICATION_MAX_RESERVATIONS];
} capability_publication_transaction_t;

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
 * destroy 会在derivation + table锁下abort active RESERVED receive并退还其
 * quota charge；之后安装稳定返回 -EPIPE，旧 handle 不再命中 entry。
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
/* Also snapshots the complete entry rights at the same lookup linearization. */
int capability_lookup_with_rights(capability_table_t *table,
	cap_handle_t handle, kobject_type_t expected_type,
	uint64_t required_rights, kobject_t **out_object, uint64_t *out_rights);
/* Lookup plus atomic validation that requested child flags only attenuate. */
int capability_lookup_attenuated(capability_table_t *table,
	cap_handle_t handle, kobject_type_t expected_type,
	uint64_t required_rights, uint32_t requested_flags,
	kobject_t **out_object);
/* inspect/wait 使用：允许 DEAD lifecycle，具体操作仍必须验证对象 state。 */
int capability_lookup_inspect(capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	kobject_t **out_object);
/*
 * Atomically validate and remove one entry. Only the winner receives an
 * operation reference and ownership of the detached derivation node.
 */
int capability_consume(capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	const capability_authority_ref_t *authority,
	capability_detach_t *out_detach);
void capability_detach_release(capability_detach_t *detach);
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
/* Returns false rather than waiting for an in-flight callback reader. */
bool capability_dependency_try_detach(capability_dependency_t *dependency);
int capability_dependency_error(const capability_dependency_t *dependency);
int capability_authority_validate_frozen(capability_table_t *table,
	cap_handle_t handle, const capability_authority_ref_t *authority);

/*
 * Endpoint attachment policy accepts only MEMORY_SLICE sources. Prepare
 * validates and retains stable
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
/* Compatibility path with no fallible precommit callback. */
int capability_batch_receive_commit(capability_batch_receive_t *receive,
	capability_batch_publish_t publish, void *context);
/*
 * Precommit runs after all fallible validation while future handles remain
 * reserved. Once it publishes external output it must return success; only
 * non-failing accounting, capability mutation and postcommit follow.
 */
int capability_batch_receive_commit_phased(
	capability_batch_receive_t *receive, capability_precommit_t precommit,
	void *precommit_context, capability_batch_publish_t postcommit,
	void *postcommit_context);
/* Close every remaining escrow authority, with close-like descendant semantics. */
void capability_batch_discard(capability_batch_transaction_t *transaction);

void capability_publication_reservation_set_init(
	capability_publication_reservation_set_t *set);
void capability_publication_reservation_set_set_terminal(
	capability_publication_reservation_set_t *set,
	capability_publication_terminal_t terminal, void *context);
void capability_publication_init(
	capability_publication_transaction_t *transaction);
int capability_publication_add_install(
	capability_publication_transaction_t *transaction,
	capability_table_t *table, kobject_t *object, uint64_t rights,
	uint32_t flags);
/* Dependency is attached atomically before the publication callback runs. */
int capability_publication_add_dependent_install(
	capability_publication_transaction_t *transaction,
	capability_table_t *table, kobject_t *object, uint64_t rights,
	uint32_t flags, capability_dependency_t *dependency,
	capability_dependency_wake_t wake, void *wake_context);
int capability_publication_add_consume(
	capability_publication_transaction_t *transaction,
	capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	const capability_authority_ref_t *authority);
int capability_publication_adopt(
	capability_publication_transaction_t *transaction,
	capability_publication_reservation_set_t *set);
int capability_publication_add_adopted_install(
	capability_publication_transaction_t *transaction,
	capability_publication_tag_t tag, kobject_t *object, uint64_t rights,
	uint32_t flags);
int capability_publication_add_future(
	capability_publication_transaction_t *transaction,
	capability_publication_reservation_set_t *set,
	capability_table_t *table, capability_publication_tag_t tag);
int capability_publication_prepare(
	capability_publication_transaction_t *transaction,
	cap_handle_t install_handles[CAP_PUBLICATION_MAX_INSTALLS],
	cap_handle_t future_handles[CAP_PUBLICATION_MAX_RESERVATIONS]);
int capability_publication_commit(
	capability_publication_transaction_t *transaction,
	capability_batch_publish_t publish, void *context);
int capability_publication_commit_phased(
	capability_publication_transaction_t *transaction,
	capability_precommit_t precommit, void *precommit_context,
	capability_batch_publish_t postcommit, void *postcommit_context);
/* Atomically removes the consumed capability before long-running preparation. */
int capability_publication_admit(
	capability_publication_transaction_t *transaction,
	capability_batch_publish_t publish, void *context);
void capability_publication_abort_admitted(
	capability_publication_transaction_t *transaction, int terminal_error);
void capability_publication_abort(
	capability_publication_transaction_t *transaction, int terminal_error);
void capability_publication_reservation_set_abort(
	capability_publication_reservation_set_t *set, int terminal_error);

#ifdef ZERO_HOST_TEST
typedef struct capability_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
	void (*lock)(void);
	void (*unlock)(void);
} capability_test_backend_t;
void capability_set_test_backend(const capability_test_backend_t *backend);
#endif
