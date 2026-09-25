/*
 * Capability table 与 derivation tree 实现。
 *
 * capability_derivation_lock 是跨 process lineage 的全局事务边界；所有操作先取
 * derivation lock，再按地址顺序取得一到两个 table lock。这样 derive/move/revoke
 * 可以原子观察 entry 与 parent-child 关系，不会出现半安装 child。
 *
 * 每个 derivation node 持有一个 object strong reference。entry 只是 node 的当前位置；
 * move 改变位置但不创建新 lineage，duplicate/derive 创建 child。close 只移除当前位置，
 * descendants 仍然有效。没有 entry 且没有 children 的 node 会沿 ancestor 链被剪枝。
 *
 * revoke 持有 derivation lock 完成 subtree 的逻辑失效和逐表 entry 清理，避免
 * derive/move 在撤销过程中重新接入节点；离开全局锁后才释放 object reference 和
 * node 内存。table slot、CAP_DERIVATION_MAX_DEPTH 和 authority-tree 总节点配额
 * 共同为同步关键区提供硬上限。
 * resource-account transfer is invoked only after derivation/table locks are
 * held; accounting never calls back into capability code.
 *
 * 详见 doc/learning/capability-and-kobject.md
 */
#include <kernel/capability.h>
#include <kernel/integration_test.h>
#include <kernel/resource_account.h>

#include <mm/kmalloc.h>
#include <mm/memory_slice.h>

#include <utils/atomic.h>
#include <kernel/panic.h>
#include <utils/list.h>
#include <utils/memutils.h>

typedef struct capability_node {
	kobject_t *object;
	struct capability_node *parent;
	struct capability_node *authority_root;
	list_node_t children;
	list_node_t sibling_node;
	list_node_t cleanup_node;
	capability_table_t *table;
	uint32_t slot;
	uint16_t depth;
	uint16_t authority_nodes;
	uint64_t authority_incarnation;
	enum {
		CAP_NODE_NOWHERE,
		CAP_NODE_TABLE,
		CAP_NODE_ESCROW,
	} location;
	cap_escrow_t *escrow_owner;
	uint8_t escrow_index;
	bool revoked;
	bool detach_owned;
	list_node_t dependencies;
} capability_node_t;

typedef enum cap_escrow_state {
	CAP_ESCROW_PREPARED,
	CAP_ESCROW_PUBLISHED,
	CAP_ESCROW_RECEIVE_RESERVED,
	CAP_ESCROW_RETIRED,
} cap_escrow_state_t;

typedef struct cap_escrow_record {
	capability_batch_item_t item;
	capability_authority_ref_t authority;
	capability_node_t *source_node;
	capability_node_t *allocated_node;
	capability_node_t *node;
} cap_escrow_record_t;

typedef struct cap_escrow_pending_cleanup {
	resource_account_transfer_ticket_t ticket;
	list_node_t nodes;
	kobject_t *objects[CAP_BATCH_MAX_ATTACHMENTS];
	capability_node_t *allocated_nodes[CAP_BATCH_MAX_ATTACHMENTS];
	resource_account_t *source_account;
	size_t source_category;
	uint32_t source_count;
	uint64_t generation;
	bool active;
	bool release_authorities;
	bool debit_source;
	bool release_source;
	bool drop_reservation_pin;
	bool drop_cleanup_pin;
} cap_escrow_pending_cleanup_t;

struct cap_escrow {
	volatile uint32_t references;
	capability_table_t *source_table;
	capability_table_t *target_table;
	resource_account_t *move_source_account;
	size_t move_resource_category;
	uint32_t move_count;
	uint32_t count;
	uint32_t reservation_count;
	uint64_t next_cookie;
	cap_escrow_receive_cookie_t active_cookie;
	cap_escrow_state_t state;
	bool revoked;
	cap_handle_t handles[CAP_BATCH_MAX_ATTACHMENTS];
	resource_account_transfer_ticket_t move_transfer;
	cap_escrow_record_t records[CAP_BATCH_MAX_ATTACHMENTS];
	cap_escrow_pending_cleanup_t pending;
};

typedef struct capability_publication_cleanup {
	list_node_t nodes;
	list_node_t completed_dependencies;
	kobject_t *consume_object;
	uint32_t terminal_count;
	capability_publication_terminal_t terminals[2];
	void *terminal_contexts[2];
	int terminal_errors[2];
} capability_publication_cleanup_t;

static ranked_spinlock_t capability_derivation_lock =
	RANKED_SPINLOCK_INITIALIZER(
		LOCK_RANK_CAP_DERIVATION, "capability.derivation");
static uint64_t capability_next_authority_incarnation = 1;
static void capability_cleanup_nodes(list_node_t *cleanup);
static void capability_dependency_wake_completed(list_node_t *completed);
static void capability_publication_abort_transaction_locked(
	capability_publication_transaction_t *transaction, int terminal_error,
	capability_publication_cleanup_t *cleanup);
static void capability_publication_abort_set_locked(
	capability_publication_reservation_set_t *set, int terminal_error,
	capability_publication_cleanup_t *cleanup);
static void capability_publication_release_roots(
	capability_publication_transaction_t *transaction);
static void cap_escrow_abort_reservation_locked(cap_escrow_t *escrow,
	cap_escrow_cleanup_t *cleanup);

static void capability_publication_cleanup_init(
		capability_publication_cleanup_t *cleanup) {
	list_init(&cleanup->nodes);
	list_init(&cleanup->completed_dependencies);
	cleanup->consume_object = NULL;
	cleanup->terminal_count = 0;
}

static void capability_publication_cleanup_add_terminal(
		capability_publication_cleanup_t *cleanup,
		capability_publication_reservation_set_t *set, int error) {
	if(!cleanup || !set || !set->terminal) return;
	if(cleanup->terminal_count >= 2)
		panic("capability: publication terminal cleanup overflow");
	uint32_t index = cleanup->terminal_count++;
	cleanup->terminals[index] = set->terminal;
	cleanup->terminal_contexts[index] = set->terminal_context;
	cleanup->terminal_errors[index] = error;
}

static void capability_publication_cleanup_finish(
		capability_publication_cleanup_t *cleanup) {
	capability_dependency_wake_completed(&cleanup->completed_dependencies);
	capability_cleanup_nodes(&cleanup->nodes);
	if(cleanup->consume_object) kobject_put(cleanup->consume_object);
	for(uint32_t i = 0; i < cleanup->terminal_count; i++)
		cleanup->terminals[i](cleanup->terminal_contexts[i],
			cleanup->terminal_errors[i]);
}
#ifdef ZERO_HOST_TEST
static capability_test_backend_t test_backend;

void capability_set_test_backend(const capability_test_backend_t *backend) {
	test_backend = backend ? *backend : (capability_test_backend_t){0};
}
#endif

static void *capability_allocate(size_t size) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free)
		return test_backend.allocate(size);
#endif
	return kmalloc(size, 0);
}

static void capability_free(void *allocation) {
#ifdef ZERO_HOST_TEST
	if(test_backend.allocate && test_backend.free) {
		test_backend.free(allocation);
		return;
	}
#endif
	kfree(allocation);
}

static irq_flags_t capability_lock(ranked_spinlock_t *lock) {
#ifdef ZERO_HOST_TEST
	if(test_backend.lock && test_backend.unlock) {
		test_backend.lock();
		return 0;
	}
#endif
	return ranked_spinlock_acquire(lock);
}

static void capability_unlock(ranked_spinlock_t *lock, irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	if(test_backend.lock && test_backend.unlock) {
		test_backend.unlock();
		return;
	}
#endif
	ranked_spinlock_release(lock, flags);
}

/* Keep hosted tests out of privileged IRQ instructions. */
#define ranked_spinlock_acquire capability_lock
#define ranked_spinlock_release capability_unlock
#define kmalloc(size, flags) capability_allocate(size)
#define kfree capability_free

static capability_entry_t *capability_entry_at(capability_table_t *table,
	uint32_t slot) {
	if(!table || slot == CAP_SLOT_INVALID || slot >= CAP_TABLE_MAX_SLOTS)
		return NULL;

	uint32_t root_index = slot >> CAP_TABLE_LEAF_BITS;
	capability_leaf_t *leaf = table->leaves[root_index];
	if(!leaf) return NULL;

	return &leaf->entries[slot & (CAP_TABLE_LEAF_ENTRIES - 1)];
}

/* 在不持有 capability 锁时分配 leaf，再用 table lock 发布。 */
static int capability_prepare_slots(capability_table_t *table, uint32_t count) {
	capability_leaf_t *candidate = NULL;

	while(1) {
		uint32_t missing_root = CAP_TABLE_ROOT_ENTRIES;
		uint32_t available = 0;
		irq_flags_t irq_flags = ranked_spinlock_acquire(&table->lock);
		if(!table->accepting) {
			ranked_spinlock_release(&table->lock, irq_flags);
			if(candidate) kfree(candidate);
			return -EOBJCLOSED;
		}
		if(count > table->quota - table->occupied) {
			ranked_spinlock_release(&table->lock, irq_flags);
			if(candidate) kfree(candidate);
			return -EDQUOT;
		}

		for(uint32_t root = 0; root < CAP_TABLE_ROOT_ENTRIES; root++) {
			capability_leaf_t *leaf = table->leaves[root];
			if(!leaf) {
				if(missing_root == CAP_TABLE_ROOT_ENTRIES) missing_root = root;
				continue;
			}
			for(uint32_t index = 0; index < CAP_TABLE_LEAF_ENTRIES; index++) {
				if(root == 0 && index == 0) continue;
				capability_entry_t *entry = &leaf->entries[index];
				if(entry->state != CAP_SLOT_FREE
						&& entry->state != CAP_SLOT_TOMBSTONE) continue;
				if(entry->generation >= CAP_GENERATION_MAX) {
					entry->state = CAP_SLOT_RETIRED;
					continue;
				}
				available++;
			}
		}
		if(available >= count) {
			ranked_spinlock_release(&table->lock, irq_flags);
			if(candidate) kfree(candidate);
			return 0;
		}
		ranked_spinlock_release(&table->lock, irq_flags);

		if(missing_root == CAP_TABLE_ROOT_ENTRIES) {
			if(candidate) kfree(candidate);
			return -ENOSPC;
		}
		if(!candidate) {
			candidate = kmalloc(sizeof(*candidate), 0);
			if(!candidate) return -ENOMEM;
			memset(candidate, 0, sizeof(*candidate));
		}

		irq_flags = ranked_spinlock_acquire(&table->lock);
		if(!table->accepting) {
			ranked_spinlock_release(&table->lock, irq_flags);
			kfree(candidate);
			return -EOBJCLOSED;
		}
		if(!table->leaves[missing_root]) {
			table->leaves[missing_root] = candidate;
			candidate = NULL;
		}
		ranked_spinlock_release(&table->lock, irq_flags);
	}
}

static int capability_prepare_slot(capability_table_t *table) {
	return capability_prepare_slots(table, 1);
}

static int capability_entry_validate(capability_entry_t *entry,
	uint32_t generation) {
	if(!entry) return -EBADF;
	if(entry->state == CAP_SLOT_TOMBSTONE) {
		if(entry->generation == generation && entry->last_detach_error != 0)
			return entry->last_detach_error;
		return -ESTALE;
	}
	if(entry->state == CAP_SLOT_FREE) {
		if(entry->generation == generation && entry->last_detach_error != 0)
			return entry->last_detach_error;
		return -EBADF;
	}
	if(entry->generation != generation || entry->state == CAP_SLOT_RETIRED)
		return -ESTALE;
	if(entry->state == CAP_SLOT_RESERVED) return -EAGAIN;
	if(!entry->object || !entry->derivation)
		return -EKEYREVOKED;
	for(capability_node_t *node = entry->derivation; node; node = node->parent) {
		if(node->revoked) return -EKEYREVOKED;
	}

	return 0;
}

static int capability_reserve_slot_locked(capability_table_t *table,
		cap_slot_state_t state, bool charge_account,
		capability_entry_t **out_entry, uint32_t *out_slot) {
	if(!table->accepting) return -EOBJCLOSED;
	if(table->occupied >= table->quota) return -EDQUOT;

	for(uint32_t scanned = 0; scanned < CAP_TABLE_MAX_SLOTS - 1; scanned++) {
		uint32_t slot = 1 + ((table->allocation_hint + scanned - 1)
			% (CAP_TABLE_MAX_SLOTS - 1));
		capability_entry_t *entry = capability_entry_at(table, slot);
		if(!entry) continue;
		if(entry->state != CAP_SLOT_FREE
				&& entry->state != CAP_SLOT_TOMBSTONE) continue;

		if(entry->generation >= CAP_GENERATION_MAX) {
			entry->state = CAP_SLOT_RETIRED;
			continue;
		}
		if(charge_account && table->resource_account) {
			int ret = resource_account_charge(table->resource_account,
				table->resource_category, 1);
			if(ret != 0) return ret;
		}
		uint32_t generation = entry->generation + 1;

		entry->generation = generation;
		entry->state = state;
		entry->last_detach_error = 0;
		table->occupied++;

		table->allocation_hint = slot + 1;
		if(table->allocation_hint >= CAP_TABLE_MAX_SLOTS)
			table->allocation_hint = 1;

		*out_entry = entry;
		*out_slot = slot;
		return 0;
	}

	return -ENOSPC;
}

static void capability_release_slot_locked(capability_table_t *table,
		capability_entry_t *entry, bool debit_account) {
	entry->object = NULL;
	entry->rights = 0;
	entry->flags = 0;
	entry->derivation = NULL;
	entry->reserved_owner = NULL;
	entry->reservation_kind = CAP_RESERVATION_NONE;
	entry->reserved_index = 0;
	entry->reservation_charged = false;
	entry->state = entry->generation >= CAP_GENERATION_MAX
		? CAP_SLOT_RETIRED : CAP_SLOT_FREE;
	table->occupied--;
	if(debit_account && table->resource_account
			&& resource_account_debit(table->resource_account,
				table->resource_category, 1) != 0)
		panic("capability: resource entry underflow");
}

static void capability_tombstone_slot_locked(capability_table_t *table,
		capability_entry_t *entry, int terminal_error, bool debit_account) {
	capability_release_slot_locked(table, entry, debit_account);
	entry->state = entry->generation >= CAP_GENERATION_MAX
		? CAP_SLOT_RETIRED : CAP_SLOT_TOMBSTONE;
	entry->last_detach_error = terminal_error;
}

static int capability_attenuation_validate(uint64_t source_rights,
	uint32_t source_flags, uint64_t rights, uint32_t flags) {
	if(rights == 0 || (rights & ~source_rights)) return -EPERM;
	if(flags & ~CAP_ENTRY_FLAGS_MASK) return -EINVAL;
	if(flags & ~source_flags) return -EPERM;
	return 0;
}

static int capability_copy_validate_locked(capability_table_t *source_table,
	cap_handle_t source, uint64_t rights, uint32_t flags,
	bool require_delegatable) {
	capability_entry_t *source_entry = capability_entry_at(source_table,
		cap_handle_slot(source));
	int ret = capability_entry_validate(source_entry,
		cap_handle_generation(source));
	if(ret == 0 && atomic_load(&source_entry->object->lifecycle,
			ATOMIC_ACQUIRE) != KOBJECT_LIVE)
		ret = -EOBJCLOSED;
	if(ret == 0 && !(source_entry->rights & CAP_RIGHT_DUPLICATE)) ret = -EPERM;
	if(ret == 0 && require_delegatable
			&& !(source_entry->flags & CAP_ENTRY_DELEGATABLE))
		ret = -EPERM;
	if(ret == 0) ret = capability_attenuation_validate(source_entry->rights,
		source_entry->flags, rights, flags);
	return ret;
}

static int capability_move_validate_locked(capability_table_t *source_table,
	cap_handle_t source, uint64_t rights, uint32_t flags) {
	capability_entry_t *source_entry = capability_entry_at(source_table,
		cap_handle_slot(source));
	int ret = capability_entry_validate(source_entry,
		cap_handle_generation(source));
	if(ret == 0 && atomic_load(&source_entry->object->lifecycle,
			ATOMIC_ACQUIRE) != KOBJECT_LIVE)
		ret = -EOBJCLOSED;
	if(ret == 0 && (!(source_entry->rights & CAP_RIGHT_TRANSFER)
			|| !(source_entry->flags & CAP_ENTRY_TRANSFERABLE)))
		ret = -EPERM;
	if(ret == 0) ret = capability_attenuation_validate(source_entry->rights,
		source_entry->flags, rights, flags);
	return ret;
}

static int capability_node_create(kobject_t *object,
	capability_node_t *parent, capability_node_t **out_node) {
	*out_node = NULL;
	if(parent && parent->depth >= CAP_DERIVATION_MAX_DEPTH) return -EDEPTH;

	capability_node_t *node = kmalloc(sizeof(*node), 0);
	if(!node) return -ENOMEM;

	memset(node, 0, sizeof(*node));
	if(!kobject_try_get_live(object)) {
		kfree(node);
		return -EOBJCLOSED;
	}

	node->object = object;
	node->parent = parent;
	node->depth = parent ? parent->depth + 1 : 0;
	node->authority_root = parent ? parent->authority_root : node;
	if(parent) {
		if(node->authority_root->authority_nodes >= CAP_AUTHORITY_MAX_NODES) {
			kobject_put(node->object);
			kfree(node);
			return -EDQUOT;
		}
		node->authority_root->authority_nodes++;
	} else {
		node->authority_nodes = 1;
	}

	list_init(&node->children);
	list_init(&node->sibling_node);
	list_init(&node->cleanup_node);
	list_init(&node->dependencies);
	if(parent) list_append(&parent->children, &node->sibling_node);

	*out_node = node;
	return 0;
}

static capability_node_t *capability_node_allocate(void) {
	capability_node_t *node = kmalloc(sizeof(*node), 0);
	if(!node) return NULL;
	memset(node, 0, sizeof(*node));
	list_init(&node->children);
	list_init(&node->sibling_node);
	list_init(&node->cleanup_node);
	list_init(&node->dependencies);
	return node;
}

/* 调用者持有 derivation lock；node 的内存已在锁外分配。 */
static int capability_node_initialize(capability_node_t *node,
		kobject_t *object, capability_node_t *parent) {
	if(parent && parent->depth >= CAP_DERIVATION_MAX_DEPTH) return -EDEPTH;
	capability_node_t *root = parent ? parent->authority_root : node;
	if(parent && root->authority_nodes >= CAP_AUTHORITY_MAX_NODES)
		return -EDQUOT;
	if(!kobject_try_get_live(object)) return -EOBJCLOSED;

	node->object = object;
	node->parent = parent;
	node->depth = parent ? parent->depth + 1 : 0;
	node->authority_root = root;
	node->authority_incarnation = parent
		? parent->authority_incarnation : capability_next_authority_incarnation++;
	if(node->authority_incarnation == 0)
		panic("capability: authority incarnation exhausted");
	if(parent) root->authority_nodes++;
	else node->authority_nodes = 1;
	if(parent) list_append(&parent->children, &node->sibling_node);
	return 0;
}

static void capability_node_unaccount(capability_node_t *node) {
	capability_node_t *root = node->authority_root;
	if(!root || root->authority_nodes == 0)
		panic("capability: invalid authority node accounting");
	root->authority_nodes--;
	node->authority_root = NULL;
}

static void capability_node_attach(capability_node_t *node,
	capability_table_t *table, uint32_t slot, capability_entry_t *entry,
	uint64_t rights, uint32_t flags) {
	node->table = table;
	node->slot = slot;
	node->location = CAP_NODE_TABLE;
	node->escrow_owner = NULL;
	if(node->authority_incarnation == 0) {
		node->authority_incarnation = capability_next_authority_incarnation++;
		if(node->authority_incarnation == 0)
			panic("capability: authority incarnation exhausted");
	}
	entry->object = node->object;
	entry->rights = rights;
	entry->flags = flags;
	entry->derivation = node;
}

static void capability_node_schedule_prune(capability_node_t *node,
		list_node_t *cleanup) {
	while(node && node->location == CAP_NODE_NOWHERE
			&& !node->detach_owned && list_empty(&node->children)
			&& list_empty(&node->dependencies)) {
		capability_node_t *parent = node->parent;
		if(parent) list_remove(&node->sibling_node);
		node->parent = NULL;
		capability_node_unaccount(node);
		list_append(cleanup, &node->cleanup_node);
		node = parent;
	}
}

static void capability_dependency_complete_locked(capability_node_t *node,
		int error, list_node_t *completed) {
	list_node_t *item = node->dependencies.next;
	while(item != &node->dependencies) {
		capability_dependency_t *dependency = container_of(item,
			capability_dependency_t, node);
		item = item->next;
		if(dependency->mode == CAPABILITY_DEPENDENCY_REVOKE_ONLY
				&& error != -EKEYREVOKED)
			continue;
		list_remove(&dependency->node);
		dependency->attached = false;
		dependency->authority_node = 0;
		atomic_store(&dependency->terminal_error, error, ATOMIC_RELEASE);
		atomic_add_fetch(&dependency->readers, 1, ATOMIC_RELAXED);
		list_append(completed, &dependency->node);
	}
}

static bool capability_dependency_available(
		const capability_dependency_t *dependency) {
	return dependency && !dependency->attached
		&& dependency->authority_node == 0
		&& atomic_load(&dependency->readers, ATOMIC_ACQUIRE) == 0
		&& dependency->node.next == &dependency->node
		&& dependency->node.prev == &dependency->node;
}

static void capability_publication_attach_dependency_locked(
		capability_publication_install_t *install, capability_node_t *node) {
	capability_dependency_t *dependency = install->dependency;
	if(!dependency) return;
	dependency->authority_node = (uintptr_t)node;
	dependency->table = install->table;
	dependency->handle = install->handle;
	dependency->authority = (capability_authority_ref_t) {
		.object = node->object,
		.incarnation = node->authority_incarnation,
	};
	dependency->wake = install->dependency_wake;
	dependency->wake_context = install->dependency_wake_context;
	dependency->mode = CAPABILITY_DEPENDENCY_ALL_DETACHES;
	atomic_store(&dependency->terminal_error, 0, ATOMIC_RELEASE);
	dependency->attached = true;
	list_append(&node->dependencies, &dependency->node);
}

static void capability_dependency_wake_completed(list_node_t *completed) {
	list_node_t *item;
	while((item = list_pop(completed)) != NULL) {
		capability_dependency_t *dependency = container_of(item,
			capability_dependency_t, node);
		list_init(&dependency->node);
		INTEGRATION_HOOK_WAIT_CALLBACK(
			INTEGRATION_HOOK_WAIT_CAPABILITY_DEPENDENCY);
		dependency->wake(dependency->wake_context,
			atomic_load(&dependency->terminal_error, ATOMIC_ACQUIRE));
		atomic_sub_fetch(&dependency->readers, 1, ATOMIC_RELEASE);
	}
}

static void capability_cleanup_nodes(list_node_t *cleanup) {
	list_node_t *item;
	while((item = list_pop(cleanup)) != NULL) {
		capability_node_t *node = container_of(item,
			capability_node_t, cleanup_node);
		kobject_put(node->object);
		kfree(node);
	}
}

static void capability_lock_pair(capability_table_t *a, capability_table_t *b,
	capability_table_t **first, capability_table_t **second,
	irq_flags_t *first_irq_flags, irq_flags_t *second_irq_flags) {
	*first = (uintptr_t)a < (uintptr_t)b ? a : b;
	*second = (uintptr_t)a < (uintptr_t)b ? b : a;
	*first_irq_flags = ranked_spinlock_acquire(&(*first)->lock);
	*second_irq_flags = ranked_spinlock_acquire(&(*second)->lock);
}

void capability_table_init(capability_table_t *table, uint32_t quota) {
	memset(table, 0, sizeof(*table));
	ranked_spinlock_init(&table->lock,
		LOCK_RANK_CAP_TABLE, "capability.table");
	table->quota = quota ? quota : CAP_TABLE_DEFAULT_QUOTA;
	if(table->quota >= CAP_TABLE_MAX_SLOTS)
		table->quota = CAP_TABLE_MAX_SLOTS - 1;
	table->allocation_hint = 1;
	table->accepting = true;
}

void capability_table_bind_resource_account(capability_table_t *table,
		resource_account_t *account, size_t category) {
	if(!table || !account || category >= account->category_count)
		panic("capability: invalid resource account binding");
	table->resource_account = account;
	table->resource_category = category;
}

void capability_table_stop_accepting(capability_table_t *table) {
	if(!table) return;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&table->lock);
	table->accepting = false;
	ranked_spinlock_release(&table->lock, irq_flags);
}

void capability_table_destroy(capability_table_t *table) {
	if(!table) return;

	list_node_t cleanup;
	list_init(&cleanup);
	list_node_t completed_dependencies;
	list_init(&completed_dependencies);
	capability_leaf_t *detached_leaves[CAP_TABLE_ROOT_ENTRIES] = {0};

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);
	table->accepting = false;
	while(1) {
		void *publication_owner = NULL;
		capability_reservation_kind_t publication_kind = CAP_RESERVATION_NONE;
		for(uint32_t root = 0; root < CAP_TABLE_ROOT_ENTRIES
				&& !publication_owner; root++) {
			capability_leaf_t *leaf = table->leaves[root];
			if(!leaf) continue;
			for(uint32_t index = 0; index < CAP_TABLE_LEAF_ENTRIES; index++) {
				capability_entry_t *entry = &leaf->entries[index];
				if(entry->state != CAP_SLOT_RESERVED
						|| (entry->reservation_kind
							!= CAP_RESERVATION_PUBLICATION_TRANSACTION
							&& entry->reservation_kind
								!= CAP_RESERVATION_PUBLICATION_SET))
					continue;
				publication_owner = entry->reserved_owner;
				publication_kind = entry->reservation_kind;
				break;
			}
		}
		if(!publication_owner) break;
		ranked_spinlock_release(&table->lock, table_irq_flags);
		capability_publication_cleanup_t publication_cleanup;
		capability_publication_cleanup_init(&publication_cleanup);
		if(publication_kind == CAP_RESERVATION_PUBLICATION_TRANSACTION) {
			capability_publication_transaction_t *transaction
				= publication_owner;
			if(transaction->state != CAP_PUBLICATION_PREPARED
					&& transaction->state != CAP_PUBLICATION_ADMITTED)
				panic("capability: inactive publication owns reservation");
			capability_publication_abort_transaction_locked(transaction,
				-ECANCELED, &publication_cleanup);
		} else {
			capability_publication_reservation_set_t *set = publication_owner;
			if(set->state != CAP_PUBLICATION_RESERVATION_PREPARED
					&& set->state != CAP_PUBLICATION_RESERVATION_ADOPTING)
				panic("capability: inactive publication set owns reservation");
			capability_publication_abort_set_locked(set, -ECANCELED,
				&publication_cleanup);
		}
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		capability_publication_cleanup_finish(&publication_cleanup);
		derivation_irq_flags = ranked_spinlock_acquire(
			&capability_derivation_lock);
		table_irq_flags = ranked_spinlock_acquire(&table->lock);
	}
	while(1) {
		cap_escrow_t *owner = NULL;
		for(uint32_t root = 0; root < CAP_TABLE_ROOT_ENTRIES && !owner; root++) {
			capability_leaf_t *leaf = table->leaves[root];
			if(!leaf) continue;
			for(uint32_t index = 0; index < CAP_TABLE_LEAF_ENTRIES; index++) {
				capability_entry_t *entry = &leaf->entries[index];
				if(entry->state == CAP_SLOT_RESERVED
						&& entry->reservation_kind
							== CAP_RESERVATION_IPC_RECEIVE) {
					owner = entry->reserved_owner;
					break;
				}
			}
		}
		if(!owner) break;
		cap_escrow_cleanup_t escrow_cleanup = {0};
		if(owner->state != CAP_ESCROW_RECEIVE_RESERVED
				|| owner->target_table != table)
			panic("capability: inactive escrow owns receive reservation");
		cap_escrow_abort_reservation_locked(owner, &escrow_cleanup);
		ranked_spinlock_release(&table->lock, table_irq_flags);
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
#ifdef ZERO_HOST_TEST
		if(test_backend.escrow_cleanup_interleave)
			test_backend.escrow_cleanup_interleave(owner);
#endif
		cap_escrow_cleanup_finish(&escrow_cleanup);
		derivation_irq_flags = ranked_spinlock_acquire(
			&capability_derivation_lock);
		table_irq_flags = ranked_spinlock_acquire(&table->lock);
	}

	for(uint32_t root = 0; root < CAP_TABLE_ROOT_ENTRIES; root++) {
		capability_leaf_t *leaf = table->leaves[root];
		if(!leaf) continue;
		for(uint32_t index = 0; index < CAP_TABLE_LEAF_ENTRIES; index++) {
			capability_entry_t *entry = &leaf->entries[index];
			if(entry->state == CAP_SLOT_RESERVED)
				panic("capability: reservation survived table destroy arbitration");
			if(entry->state != CAP_SLOT_OCCUPIED || !entry->derivation) continue;
			capability_node_t *node = entry->derivation;
			capability_dependency_complete_locked(node, -EBADF,
				&completed_dependencies);
			node->location = CAP_NODE_NOWHERE;
			node->table = NULL;
			capability_release_slot_locked(table, entry, true);
			entry->last_detach_error = -EBADF;
			capability_node_schedule_prune(node, &cleanup);
		}
		detached_leaves[root] = leaf;
		table->leaves[root] = NULL;
	}
	table->occupied = 0;

	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	capability_dependency_wake_completed(&completed_dependencies);
	capability_cleanup_nodes(&cleanup);

	for(uint32_t root = 0; root < CAP_TABLE_ROOT_ENTRIES; root++) {
		if(detached_leaves[root]) kfree(detached_leaves[root]);
	}
}

int capability_install(capability_table_t *table, kobject_t *object,
	uint64_t rights, uint32_t flags, cap_handle_t *out_handle) {
	if(!table || !object || !out_handle || rights == 0
			|| (flags & ~CAP_ENTRY_FLAGS_MASK))
		return -EINVAL;

	*out_handle = CAP_HANDLE_INVALID;
	int ret = capability_prepare_slot(table);
	if(ret != 0) return ret;

	capability_node_t *node;
	ret = capability_node_create(object, NULL, &node);
	if(ret != 0) return ret;

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);

	capability_entry_t *entry = NULL;
	uint32_t slot = 0;
	ret = capability_reserve_slot_locked(table, CAP_SLOT_OCCUPIED, true,
		&entry, &slot);
	if(ret == 0) {
		capability_node_attach(node, table, slot, entry, rights, flags);
		*out_handle = cap_handle_make(slot, entry->generation);
	}

	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);

	if(ret != 0) {
		kobject_put(node->object);
		kfree(node);
	}
	return ret;
}

static int capability_lookup_mode(capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	uint32_t requested_flags, bool validate_flags, bool require_live,
	kobject_t **out_object, uint64_t *out_rights) {
	if(!table || !out_object || handle == CAP_HANDLE_INVALID
			|| required_rights == 0
			|| (validate_flags && (requested_flags & ~CAP_ENTRY_FLAGS_MASK)))
		return -EINVAL;

	*out_object = NULL;
	if(out_rights) *out_rights = 0;

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);

	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));

	if(ret == 0 && entry->object->type != expected_type) ret = -EINVAL;
	if(ret == 0 && (required_rights & ~entry->rights)) ret = -EPERM;
	if(ret == 0 && validate_flags && (requested_flags & ~entry->flags))
		ret = -EPERM;
	if(ret == 0 && require_live) {
		if(!kobject_try_get_live(entry->object)) ret = -EOBJCLOSED;
	} else if(ret == 0 && !kobject_try_get(entry->object)) {
		ret = -EOBJCLOSED;
	}
	if(ret == 0) {
		*out_object = entry->object;
		if(out_rights) *out_rights = entry->rights;
	}

	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	return ret;
}

int capability_lookup(capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	kobject_t **out_object) {
	return capability_lookup_mode(table, handle, expected_type, required_rights,
		0, false, true, out_object, NULL);
}

int capability_lookup_with_rights(capability_table_t *table,
		cap_handle_t handle, kobject_type_t expected_type,
		uint64_t required_rights, kobject_t **out_object, uint64_t *out_rights) {
	if(!out_rights) return -EINVAL;
	return capability_lookup_mode(table, handle, expected_type, required_rights,
		0, false, true, out_object, out_rights);
}

int capability_lookup_attenuated(capability_table_t *table,
		cap_handle_t handle, kobject_type_t expected_type,
		uint64_t required_rights, uint32_t requested_flags,
		kobject_t **out_object) {
	return capability_lookup_mode(table, handle, expected_type, required_rights,
		requested_flags, true, true, out_object, NULL);
}

int capability_lookup_inspect(capability_table_t *table, cap_handle_t handle,
		kobject_type_t expected_type, uint64_t required_rights,
		kobject_t **out_object) {
	return capability_lookup_mode(table, handle, expected_type, required_rights,
		0, false, false, out_object, NULL);
}

int capability_consume(capability_table_t *table, cap_handle_t handle,
		kobject_type_t expected_type, uint64_t required_rights,
		const capability_authority_ref_t *authority,
		capability_detach_t *out_detach) {
	if(!table || !out_detach || handle == CAP_HANDLE_INVALID
			|| required_rights == 0) return -EINVAL;
	memset(out_detach, 0, sizeof(*out_detach));
	list_node_t completed_dependencies;
	list_init(&completed_dependencies);

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);
	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));
	if(ret == 0 && entry->object->type != expected_type) ret = -EINVAL;
	if(ret == 0 && (required_rights & ~entry->rights)) ret = -EPERM;
	if(ret == 0 && authority && (!authority->object
			|| entry->object != authority->object
			|| entry->derivation->authority_incarnation
				!= authority->incarnation)) ret = -EKEYREVOKED;
	if(ret == 0 && !kobject_try_get_live(entry->object)) ret = -EOBJCLOSED;
	if(ret == 0) {
		capability_node_t *node = entry->derivation;
		capability_dependency_complete_locked(node, -EBADF,
			&completed_dependencies);
		node->location = CAP_NODE_NOWHERE;
		node->table = NULL;
		node->detach_owned = true;
		capability_release_slot_locked(table, entry, true);
		entry->last_detach_error = -EBADF;
		out_detach->object = node->object;
		out_detach->derivation = (uintptr_t)node;
	}
	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	capability_dependency_wake_completed(&completed_dependencies);
	return ret;
}

void capability_detach_release(capability_detach_t *detach) {
	if(!detach || !detach->object || !detach->derivation) return;
	capability_node_t *node = (capability_node_t *)detach->derivation;
	list_node_t cleanup;
	list_init(&cleanup);
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(!node->detach_owned)
		panic("capability: detached ownership released twice");
	node->detach_owned = false;
	capability_node_schedule_prune(node, &cleanup);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	kobject_put(detach->object);
	capability_cleanup_nodes(&cleanup);
	memset(detach, 0, sizeof(*detach));
}

int capability_close(capability_table_t *table, cap_handle_t handle) {
	if(!table || handle == CAP_HANDLE_INVALID) return -EINVAL;

	list_node_t cleanup;
	list_init(&cleanup);
	list_node_t completed_dependencies;
	list_init(&completed_dependencies);

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);

	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));
	if(ret == 0 && !(entry->rights & CAP_RIGHT_CLOSE)) ret = -EPERM;
	if(ret == 0) {
		capability_node_t *node = entry->derivation;
		capability_dependency_complete_locked(node, -EBADF,
			&completed_dependencies);
		node->location = CAP_NODE_NOWHERE;
		node->table = NULL;
		capability_release_slot_locked(table, entry, true);
		entry->last_detach_error = -EBADF;
		capability_node_schedule_prune(node, &cleanup);
	}

	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	capability_dependency_wake_completed(&completed_dependencies);
	capability_cleanup_nodes(&cleanup);
	return ret;
}

static int capability_copy(capability_table_t *source_table,
	cap_handle_t source, capability_table_t *target_table, uint64_t rights,
	uint32_t flags, bool require_delegatable, cap_handle_t *out_handle) {
	if(!source_table || !target_table || !out_handle
		|| source == CAP_HANDLE_INVALID)
		return -EINVAL;

	*out_handle = CAP_HANDLE_INVALID;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t source_irq_flags = ranked_spinlock_acquire(&source_table->lock);
	int ret = capability_copy_validate_locked(source_table, source, rights,
		flags, require_delegatable);
	ranked_spinlock_release(&source_table->lock, source_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	if(ret != 0) return ret;

	ret = capability_prepare_slot(target_table);
	if(ret != 0) return ret;
	capability_node_t *child = capability_node_allocate();
	if(!child) return -ENOMEM;

	derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	capability_table_t *first = source_table;
	capability_table_t *second = target_table;
	irq_flags_t first_irq_flags;
	irq_flags_t second_irq_flags = 0;
	if(source_table == target_table) {
		first_irq_flags = ranked_spinlock_acquire(&source_table->lock);
	} else {
		capability_lock_pair(source_table, target_table, &first, &second,
			&first_irq_flags, &second_irq_flags);
	}

	capability_entry_t *source_entry = capability_entry_at(source_table,
		cap_handle_slot(source));
	ret = capability_copy_validate_locked(source_table, source, rights, flags,
		require_delegatable);

	capability_entry_t *target_entry = NULL;
	uint32_t target_slot = 0;
	if(ret == 0) ret = capability_node_initialize(child,
		source_entry->object, source_entry->derivation);
	if(ret == 0) ret = capability_reserve_slot_locked(target_table,
		CAP_SLOT_OCCUPIED, true, &target_entry, &target_slot);
	if(ret == 0) {
		capability_node_attach(child, target_table, target_slot, target_entry,
			rights, flags);
		*out_handle = cap_handle_make(target_slot, target_entry->generation);
	}
	if(ret != 0 && child->parent) {
		list_remove(&child->sibling_node);
		child->parent = NULL;
		capability_node_unaccount(child);
	}

	if(source_table != target_table)
		ranked_spinlock_release(&second->lock, second_irq_flags);
	ranked_spinlock_release(&first->lock, first_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	if(ret != 0) {
		if(child->object) {
			kobject_put(child->object);
		}
		kfree(child);
	}
	return ret;
}

int capability_duplicate(capability_table_t *table, cap_handle_t source,
	uint64_t rights, uint32_t flags, cap_handle_t *out_handle) {
	return capability_copy(table, source, table, rights, flags, false, out_handle);
}

int capability_derive(capability_table_t *source_table, cap_handle_t source,
	capability_table_t *target_table, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle) {
	if(source_table == target_table) return -EINVAL;
	return capability_copy(source_table, source, target_table,
		rights, flags, true, out_handle);
}

int capability_move(capability_table_t *source_table, cap_handle_t source,
	capability_table_t *target_table, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle) {
	if(!source_table || !target_table || !out_handle
			|| source == CAP_HANDLE_INVALID || source_table == target_table)
		return -EINVAL;

	*out_handle = CAP_HANDLE_INVALID;
	list_node_t completed_dependencies;
	list_init(&completed_dependencies);
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t source_irq_flags = ranked_spinlock_acquire(&source_table->lock);
	int ret = capability_move_validate_locked(source_table, source, rights, flags);
	ranked_spinlock_release(&source_table->lock, source_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	if(ret != 0) return ret;

	ret = capability_prepare_slot(target_table);
	if(ret != 0) return ret;

	derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	capability_table_t *first;
	capability_table_t *second;
	irq_flags_t first_irq_flags;
	irq_flags_t second_irq_flags;
	capability_lock_pair(source_table, target_table, &first, &second,
		&first_irq_flags, &second_irq_flags);

	capability_entry_t *source_entry = capability_entry_at(source_table,
		cap_handle_slot(source));
	ret = capability_move_validate_locked(source_table, source, rights, flags);

	capability_entry_t *target_entry = NULL;
	uint32_t target_slot = 0;
	if(ret == 0) ret = capability_reserve_slot_locked(target_table,
		CAP_SLOT_OCCUPIED, false, &target_entry, &target_slot);
	if(ret == 0) {
		if(!source_table->resource_account && !target_table->resource_account) {
			ret = 0;
		} else if(source_table->resource_account && target_table->resource_account
				&& source_table->resource_category
					!= target_table->resource_category)
			ret = -EINVAL;
		else {
			size_t category = source_table->resource_account
				? source_table->resource_category : target_table->resource_category;
			ret = resource_account_transfer(category, 1,
				source_table->resource_account, target_table->resource_account);
		}
	}
	if(ret == 0) {
		capability_node_t *node = source_entry->derivation;
		capability_dependency_complete_locked(node, -ESTALE,
			&completed_dependencies);
		capability_release_slot_locked(source_table, source_entry, false);
		source_entry->last_detach_error = -ESTALE;
		capability_node_attach(node, target_table, target_slot, target_entry,
			rights, flags);
		*out_handle = cap_handle_make(target_slot, target_entry->generation);
	}
	if(ret != 0 && target_entry)
		capability_release_slot_locked(target_table, target_entry, false);

	ranked_spinlock_release(&second->lock, second_irq_flags);
	ranked_spinlock_release(&first->lock, first_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	capability_dependency_wake_completed(&completed_dependencies);
	return ret;
}

static void capability_revoke_subtree_locked(capability_node_t *node,
		list_node_t *cleanup, list_node_t *completed_dependencies) {
	while(!list_empty(&node->children)) {
		capability_node_t *child = container_of(node->children.next,
			capability_node_t, sibling_node);
		list_remove(&child->sibling_node);
		child->parent = NULL;
		capability_revoke_subtree_locked(child, cleanup,
			completed_dependencies);
	}
	capability_dependency_complete_locked(node, -EKEYREVOKED,
		completed_dependencies);

	if(node->location == CAP_NODE_TABLE) {
		capability_table_t *table = node->table;
		irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);
		capability_entry_t *entry = capability_entry_at(table, node->slot);
		if(entry && entry->state == CAP_SLOT_OCCUPIED
				&& entry->derivation == node) {
			capability_release_slot_locked(table, entry, true);
			entry->last_detach_error = -EKEYREVOKED;
		}
		ranked_spinlock_release(&table->lock, table_irq_flags);
		node->location = CAP_NODE_NOWHERE;
		node->table = NULL;
	} else if(node->location == CAP_NODE_ESCROW) {
		cap_escrow_t *owner = node->escrow_owner;
		if(owner && node->escrow_index < owner->count
				&& owner->records[node->escrow_index].node == node) {
			owner->records[node->escrow_index].node = NULL;
			owner->revoked = true;
		}
		node->location = CAP_NODE_NOWHERE;
		node->escrow_owner = NULL;
	}

	if(node->detach_owned) {
		/* A consume winner owns this node until capability_detach_release(). */
		capability_node_unaccount(node);
		node->authority_root = node;
		node->authority_nodes = 1;
		node->parent = NULL;
		node->revoked = true;
	} else {
		capability_node_unaccount(node);
		list_append(cleanup, &node->cleanup_node);
	}
}

int capability_revoke(capability_table_t *table, cap_handle_t handle) {
	if(!table || handle == CAP_HANDLE_INVALID) return -EINVAL;

	list_node_t cleanup;
	list_init(&cleanup);
	list_node_t completed_dependencies;
	list_init(&completed_dependencies);

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);

	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));
	if(ret == 0 && (!(entry->rights & CAP_RIGHT_REVOKE)
			|| !(entry->flags & CAP_ENTRY_REVOCABLE)))
		ret = -EPERM;
	capability_node_t *node = ret == 0 ? entry->derivation : NULL;
	list_node_t ancestor_cleanup;
	list_init(&ancestor_cleanup);
	if(node) {
		node->revoked = true;
		capability_node_t *parent = node->parent;
		if(parent) {
			list_remove(&node->sibling_node);
			node->parent = NULL;
			capability_node_schedule_prune(parent, &ancestor_cleanup);
		}
	}

	ranked_spinlock_release(&table->lock, table_irq_flags);
	if(node) capability_revoke_subtree_locked(node, &cleanup,
		&completed_dependencies);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);

	capability_dependency_wake_completed(&completed_dependencies);
	capability_cleanup_nodes(&ancestor_cleanup);
	capability_cleanup_nodes(&cleanup);
	return ret;
}

static bool capability_node_is_ancestor(capability_node_t *ancestor,
		capability_node_t *node) {
	for(capability_node_t *current = node; current; current = current->parent) {
		if(current == ancestor) return true;
	}
	return false;
}

int capability_authority_ref_acquire(capability_table_t *table,
		cap_handle_t handle, capability_authority_ref_t *out_ref) {
	if(!table || !out_ref || handle == CAP_HANDLE_INVALID) return -EINVAL;
	memset(out_ref, 0, sizeof(*out_ref));

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);
	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));
	if(ret == 0 && !kobject_try_get(entry->object)) ret = -EOBJCLOSED;
	if(ret == 0) {
		out_ref->object = entry->object;
		out_ref->incarnation = entry->derivation->authority_incarnation;
	}
	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	return ret;
}

void capability_authority_ref_release(capability_authority_ref_t *ref) {
	if(!ref || !ref->object) return;
	kobject_put(ref->object);
	ref->object = NULL;
	ref->incarnation = 0;
}

void capability_dependency_init(capability_dependency_t *dependency) {
	if(!dependency) return;
	memset(dependency, 0, sizeof(*dependency));
	list_init(&dependency->node);
}

int capability_dependency_attach(capability_table_t *table,
		cap_handle_t handle, const capability_authority_ref_t *authority,
		capability_dependency_wake_t wake, void *wake_context,
		capability_dependency_t *dependency) {
	return capability_dependency_attach_mode(table, handle, authority,
		CAPABILITY_DEPENDENCY_ALL_DETACHES, wake, wake_context, dependency);
}

int capability_dependency_attach_mode(capability_table_t *table,
		cap_handle_t handle, const capability_authority_ref_t *authority,
		capability_dependency_mode_t mode, capability_dependency_wake_t wake,
		void *wake_context, capability_dependency_t *dependency) {
	if(!table || handle == CAP_HANDLE_INVALID || !authority
			|| !authority->object || authority->incarnation == 0 || !wake
			|| !dependency || dependency->attached
			|| (mode != CAPABILITY_DEPENDENCY_ALL_DETACHES
				&& mode != CAPABILITY_DEPENDENCY_REVOKE_ONLY)
			|| atomic_load(&dependency->readers, ATOMIC_ACQUIRE) != 0)
		return -EINVAL;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);
	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));
	if(ret != 0 && entry
			&& entry->generation == cap_handle_generation(handle)
			&& entry->last_detach_error != 0)
		ret = entry->last_detach_error;
	if(ret == 0 && (entry->object != authority->object
			|| entry->derivation->authority_incarnation != authority->incarnation))
		ret = -EKEYREVOKED;
	if(ret == 0) {
		dependency->authority_node = (uintptr_t)entry->derivation;
		dependency->table = table;
		dependency->handle = handle;
		dependency->authority = *authority;
		dependency->wake = wake;
		dependency->wake_context = wake_context;
		dependency->mode = mode;
		atomic_store(&dependency->terminal_error, 0, ATOMIC_RELEASE);
		dependency->attached = true;
		list_append(&entry->derivation->dependencies, &dependency->node);
	}
	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	return ret;
}

void capability_dependency_detach(capability_dependency_t *dependency) {
	if(!dependency) return;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(dependency->attached) {
		capability_node_t *node = (capability_node_t *)dependency->authority_node;
		list_remove(&dependency->node);
		list_init(&dependency->node);
		dependency->attached = false;
		dependency->authority_node = 0;
		list_node_t cleanup;
		list_init(&cleanup);
		capability_node_schedule_prune(node, &cleanup);
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		while(atomic_load(&dependency->readers, ATOMIC_ACQUIRE) != 0)
			asm volatile("pause");
		capability_cleanup_nodes(&cleanup);
		return;
	}
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	while(atomic_load(&dependency->readers, ATOMIC_ACQUIRE) != 0)
		asm volatile("pause");
}

bool capability_dependency_try_detach(capability_dependency_t *dependency) {
	if(!dependency) return true;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(atomic_load(&dependency->readers, ATOMIC_ACQUIRE) != 0) {
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		return false;
	}
	if(!dependency->attached) {
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		return true;
	}
	capability_node_t *node = (capability_node_t *)dependency->authority_node;
	list_remove(&dependency->node);
	list_init(&dependency->node);
	dependency->attached = false;
	dependency->authority_node = 0;
	list_node_t cleanup;
	list_init(&cleanup);
	capability_node_schedule_prune(node, &cleanup);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	capability_cleanup_nodes(&cleanup);
	return true;
}

int capability_dependency_error(const capability_dependency_t *dependency) {
	return dependency
		? atomic_load(&dependency->terminal_error, ATOMIC_ACQUIRE) : -EINVAL;
}

int capability_authority_validate_frozen(capability_table_t *table,
		cap_handle_t handle, const capability_authority_ref_t *authority) {
	if(!table || handle == CAP_HANDLE_INVALID || !authority
			|| !authority->object || authority->incarnation == 0)
		return -EINVAL;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);
	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));
	if(ret != 0 && entry
			&& entry->generation == cap_handle_generation(handle)
			&& entry->last_detach_error != 0)
		ret = entry->last_detach_error;
	if(ret == 0 && (entry->object != authority->object
			|| entry->derivation->authority_incarnation != authority->incarnation))
		ret = -EKEYREVOKED;
	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	return ret;
}

static void cap_escrow_get_locked(cap_escrow_t *escrow) {
	if(atomic_fetch_add(&escrow->references, 1, ATOMIC_RELAXED) == UINT32_MAX)
		panic("capability: escrow reference overflow");
}

static void cap_escrow_pending_begin_locked(cap_escrow_t *escrow,
		cap_escrow_cleanup_t *cleanup) {
	if(!cleanup) panic("capability: missing escrow cleanup token");
	if(escrow->pending.active) {
		if(!cleanup->owner) return;
		if(cleanup->owner == escrow
				&& cleanup->generation == escrow->pending.generation) return;
		panic("capability: conflicting escrow cleanup token");
	}
	if(cleanup->owner || cleanup->generation)
		panic("capability: non-empty escrow cleanup token");
	uint64_t generation = escrow->pending.generation + 1;
	if(generation == 0) panic("capability: escrow cleanup generation exhausted");
	memset(&escrow->pending, 0, sizeof(escrow->pending));
	list_init(&escrow->pending.nodes);
	escrow->pending.active = true;
	escrow->pending.generation = generation;
	escrow->pending.drop_cleanup_pin = true;
	cap_escrow_get_locked(escrow);
	cleanup->owner = escrow;
	cleanup->generation = generation;
}

static void cap_escrow_release_authorities(cap_escrow_t *escrow) {
	for(uint32_t i = 0; i < escrow->count; i++)
		capability_authority_ref_release(&escrow->records[i].authority);
}

void cap_escrow_put(cap_escrow_t *escrow) {
	if(!escrow) return;
	if(atomic_sub_fetch(&escrow->references, 1, ATOMIC_ACQ_REL) != 0) return;
	irq_flags_t flags = ranked_spinlock_acquire(&capability_derivation_lock);
	if(escrow->state != CAP_ESCROW_RETIRED || escrow->pending.active)
		panic("capability: last put on live escrow");
	ranked_spinlock_release(&capability_derivation_lock, flags);
	kfree(escrow);
}

void cap_escrow_cleanup_finish(cap_escrow_cleanup_t *cleanup) {
	if(!cleanup || !cleanup->owner) return;
	cap_escrow_t *escrow = cleanup->owner;
	cap_escrow_pending_cleanup_t local = {0};
	list_init(&local.nodes);
	irq_flags_t flags = ranked_spinlock_acquire(&capability_derivation_lock);
	if(!escrow->pending.active
			|| escrow->pending.generation != cleanup->generation)
		panic("capability: stale escrow cleanup token");
	local = escrow->pending;
	list_init(&local.nodes);
	list_node_t *item;
	while((item = list_pop(&escrow->pending.nodes)) != NULL)
		list_append(&local.nodes, item);
	escrow->pending.active = false;
	escrow->pending.release_authorities = false;
	escrow->pending.debit_source = false;
	escrow->pending.release_source = false;
	escrow->pending.drop_reservation_pin = false;
	escrow->pending.drop_cleanup_pin = false;
	cleanup->owner = NULL;
	cleanup->generation = 0;
	ranked_spinlock_release(&capability_derivation_lock, flags);
#ifdef ZERO_HOST_TEST
	if(test_backend.escrow_cleanup_finish)
		test_backend.escrow_cleanup_finish();
#endif
	if(local.ticket.state == RESOURCE_ACCOUNT_TRANSFER_COMMIT_PENDING_FINISH
			|| local.ticket.state == RESOURCE_ACCOUNT_TRANSFER_ABORT_PENDING_FINISH)
		resource_account_transfer_finish(&local.ticket);
	if(local.debit_source && local.source_account
			&& resource_account_debit(local.source_account,
				local.source_category, local.source_count) != 0)
		panic("capability: escrow source accounting underflow");
	if(local.release_source && local.source_account)
		resource_account_release(local.source_account);
	if(local.release_authorities) cap_escrow_release_authorities(escrow);
	for(uint32_t i = 0; i < CAP_BATCH_MAX_ATTACHMENTS; i++) {
		if(local.objects[i]) kobject_put(local.objects[i]);
		if(local.allocated_nodes[i]) kfree(local.allocated_nodes[i]);
	}
	capability_cleanup_nodes(&local.nodes);
	if(local.drop_reservation_pin) cap_escrow_put(escrow);
	if(local.drop_cleanup_pin) cap_escrow_put(escrow);
}

uint32_t cap_escrow_count(const cap_escrow_t *escrow) {
	return escrow ? escrow->count : 0;
}

int cap_escrow_item_result(const cap_escrow_t *escrow, uint32_t index,
		cap_escrow_item_result_t *out_result) {
	if(!escrow || !out_result || index >= escrow->count) return -EINVAL;
	out_result->rights = escrow->records[index].item.rights;
	out_result->flags = escrow->records[index].item.flags;
	return 0;
}

int cap_escrow_memory_slice_length(const cap_escrow_t *escrow,
		uint32_t index, uint64_t *out_length) {
	if(!escrow || !out_length || index >= escrow->count) return -EINVAL;
	kobject_t *object = escrow->records[index].authority.object;
	if(!object || object->type != KOBJECT_TYPE_MEMORY_SLICE) return -EINVAL;
	*out_length = container_of(object, memory_slice_t, object)->length;
	return 0;
}

int cap_escrow_item_authority_acquire(const cap_escrow_t *escrow,
		uint32_t index, capability_authority_ref_t *out_ref) {
	if(!escrow || !out_ref || index >= escrow->count) return -EINVAL;
	memset(out_ref, 0, sizeof(*out_ref));
	kobject_t *object = escrow->records[index].authority.object;
	if(!object || !kobject_try_get(object)) return -EOBJCLOSED;
	*out_ref = escrow->records[index].authority;
	return 0;
}

int cap_escrow_prepare(capability_table_t *source_table,
		const capability_batch_item_t *items, uint32_t count,
		cap_escrow_t **out_escrow) {
	if(out_escrow) *out_escrow = NULL;
	if(!source_table || !items || !out_escrow || count == 0
			|| count > CAP_BATCH_MAX_ATTACHMENTS) return -EINVAL;
	cap_escrow_t *escrow = kmalloc(sizeof(*escrow), 0);
	if(!escrow) return -ENOMEM;
	memset(escrow, 0, sizeof(*escrow));
	escrow->references = 1;
	escrow->source_table = source_table;
	escrow->count = count;
	escrow->state = CAP_ESCROW_PREPARED;
	list_init(&escrow->pending.nodes);
	for(uint32_t i = 0; i < count; i++) {
		if(items[i].mode != CAP_BATCH_COPY && items[i].mode != CAP_BATCH_MOVE) {
			cap_escrow_cleanup_t cleanup = {0};
			cap_escrow_abort(escrow, &cleanup);
			cap_escrow_cleanup_finish(&cleanup);
			cap_escrow_put(escrow);
			return -EINVAL;
		}
		escrow->records[i].item = items[i];
		if(items[i].mode == CAP_BATCH_COPY) {
			escrow->records[i].allocated_node = capability_node_allocate();
			if(!escrow->records[i].allocated_node) {
				cap_escrow_cleanup_t cleanup = {0};
				cap_escrow_abort(escrow, &cleanup);
				cap_escrow_cleanup_finish(&cleanup);
				cap_escrow_put(escrow);
				return -ENOMEM;
			}
		}
	}
	irq_flags_t derivation_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	irq_flags_t table_flags = ranked_spinlock_acquire(&source_table->lock);
	int ret = source_table->accepting ? 0 : -EOBJCLOSED;
	for(uint32_t i = 0; i < count && ret == 0; i++) {
		cap_escrow_record_t *record = &escrow->records[i];
		ret = record->item.mode == CAP_BATCH_COPY
			? capability_copy_validate_locked(source_table, record->item.source,
				record->item.rights, record->item.flags, true)
			: capability_move_validate_locked(source_table, record->item.source,
				record->item.rights, record->item.flags);
		capability_entry_t *entry = capability_entry_at(source_table,
			cap_handle_slot(record->item.source));
		if(ret == 0 && entry->object->type != KOBJECT_TYPE_MEMORY_SLICE)
			ret = -EINVAL;
		if(ret == 0) record->source_node = entry->derivation;
		for(uint32_t prior = 0; prior < i && ret == 0; prior++) {
			capability_node_t *other = escrow->records[prior].source_node;
			if(record->item.source == escrow->records[prior].item.source
					|| record->source_node == other
					|| capability_node_is_ancestor(record->source_node, other)
					|| capability_node_is_ancestor(other, record->source_node))
				ret = -EINVAL;
		}
		if(ret == 0 && !kobject_try_get(entry->object)) ret = -EOBJCLOSED;
		if(ret == 0) record->authority = (capability_authority_ref_t) {
			.object = entry->object,
			.incarnation = entry->derivation->authority_incarnation,
		};
	}
	ranked_spinlock_release(&source_table->lock, table_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_flags);
	if(ret != 0) {
		cap_escrow_cleanup_t cleanup = {0};
		cap_escrow_abort(escrow, &cleanup);
		cap_escrow_cleanup_finish(&cleanup);
		cap_escrow_put(escrow);
		return ret;
	}
	*out_escrow = escrow;
	return 0;
}

void cap_escrow_abort(cap_escrow_t *escrow, cap_escrow_cleanup_t *cleanup) {
	if(!escrow || !cleanup) return;
	irq_flags_t flags = ranked_spinlock_acquire(&capability_derivation_lock);
	if(escrow->state == CAP_ESCROW_PREPARED) {
		escrow->state = CAP_ESCROW_RETIRED;
		cap_escrow_pending_begin_locked(escrow, cleanup);
		escrow->pending.release_authorities = true;
		for(uint32_t i = 0; i < escrow->count; i++) {
			escrow->pending.allocated_nodes[i]
				= escrow->records[i].allocated_node;
			escrow->records[i].allocated_node = NULL;
		}
	}
	ranked_spinlock_release(&capability_derivation_lock, flags);
}

int cap_escrow_publish(cap_escrow_t *escrow,
		capability_batch_publish_t publish, void *context,
		cap_escrow_cleanup_t *cleanup) {
	if(!escrow || !publish || !cleanup || cleanup->owner) return -EINVAL;
	capability_table_t *source = escrow->source_table;
	irq_flags_t derivation_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(escrow->state != CAP_ESCROW_PREPARED || escrow->pending.active) {
		ranked_spinlock_release(&capability_derivation_lock, derivation_flags);
		return -EINVAL;
	}
	irq_flags_t table_flags = ranked_spinlock_acquire(&source->lock);
	list_node_t completed;
	list_init(&completed);
	int ret = source->accepting ? 0 : -EOBJCLOSED;
	uint32_t initialized = 0;
	for(uint32_t i = 0; i < escrow->count && ret == 0; i++) {
		cap_escrow_record_t *record = &escrow->records[i];
		ret = record->item.mode == CAP_BATCH_COPY
			? capability_copy_validate_locked(source, record->item.source,
				record->item.rights, record->item.flags, true)
			: capability_move_validate_locked(source, record->item.source,
				record->item.rights, record->item.flags);
		capability_entry_t *entry = capability_entry_at(source,
			cap_handle_slot(record->item.source));
		if(ret == 0 && (entry->derivation != record->source_node
				|| entry->object != record->authority.object)) ret = -ESTALE;
		if(ret == 0 && entry->derivation->authority_incarnation
				!= record->authority.incarnation) ret = -EKEYREVOKED;
	}
	for(uint32_t i = 0; i < escrow->count && ret == 0; i++) {
		cap_escrow_record_t *record = &escrow->records[i];
		if(record->item.mode != CAP_BATCH_COPY) continue;
		ret = capability_node_initialize(record->allocated_node,
			record->authority.object, record->source_node);
		if(ret == 0) initialized = i + 1;
	}
	if(ret != 0) {
		for(uint32_t i = 0; i < initialized; i++) {
			capability_node_t *node = escrow->records[i].allocated_node;
			if(!node || !node->parent) continue;
			list_remove(&node->sibling_node);
			node->parent = NULL;
			capability_node_unaccount(node);
			cap_escrow_pending_begin_locked(escrow, cleanup);
			escrow->pending.objects[i] = node->object;
			node->object = NULL;
		}
		ranked_spinlock_release(&source->lock, table_flags);
		ranked_spinlock_release(&capability_derivation_lock, derivation_flags);
		return ret;
	}
	for(uint32_t i = 0; i < escrow->count; i++) {
		cap_escrow_record_t *record = &escrow->records[i];
		capability_node_t *node = record->allocated_node;
		if(record->item.mode == CAP_BATCH_MOVE) {
			capability_entry_t *entry = capability_entry_at(source,
				cap_handle_slot(record->item.source));
			node = entry->derivation;
			capability_dependency_complete_locked(node, -ESTALE, &completed);
			capability_release_slot_locked(source, entry, false);
			entry->last_detach_error = -ESTALE;
			escrow->move_count++;
		} else record->allocated_node = NULL;
		node->location = CAP_NODE_ESCROW;
		node->table = NULL;
		node->escrow_owner = escrow;
		node->escrow_index = i;
		record->node = node;
	}
	if(escrow->move_count && source->resource_account) {
		if(!resource_account_try_get(source->resource_account))
			panic("capability: live source account lost during escrow");
		escrow->move_source_account = source->resource_account;
		escrow->move_resource_category = source->resource_category;
	}
	escrow->state = CAP_ESCROW_PUBLISHED;
	publish(context);
	ranked_spinlock_release(&source->lock, table_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_flags);
	capability_dependency_wake_completed(&completed);
	return 0;
}

static bool cap_escrow_reservation_matches_locked(cap_escrow_t *escrow) {
	capability_table_t *table = escrow->target_table;
	for(uint32_t i = 0; i < escrow->reservation_count; i++) {
		capability_entry_t *entry = capability_entry_at(table,
			cap_handle_slot(escrow->handles[i]));
		if(!entry || entry->state != CAP_SLOT_RESERVED
				|| entry->generation != cap_handle_generation(escrow->handles[i])
				|| entry->reserved_owner != escrow
				|| entry->reservation_kind != CAP_RESERVATION_IPC_RECEIVE
				|| entry->reserved_index != i) return false;
	}
	return true;
}

int cap_escrow_reserve_receive(cap_escrow_t *escrow,
		capability_table_t *target_table,
		cap_escrow_receive_cookie_t *out_cookie,
		cap_handle_t out_handles[CAP_BATCH_MAX_ATTACHMENTS]) {
	if(!escrow || !target_table || !out_cookie || !out_handles) return -EINVAL;
	*out_cookie = (cap_escrow_receive_cookie_t){0};
	for(uint32_t i = 0; i < CAP_BATCH_MAX_ATTACHMENTS; i++)
		out_handles[i] = CAP_HANDLE_INVALID;
	irq_flags_t flags = ranked_spinlock_acquire(&capability_derivation_lock);
	int ret = escrow->state == CAP_ESCROW_PUBLISHED && !escrow->pending.active
		? 0 : escrow->state == CAP_ESCROW_PUBLISHED ? -EBUSY : -ESTALE;
	uint32_t count = escrow->count;
	uint32_t move_count = escrow->move_count;
	resource_account_t *source_account = escrow->move_source_account;
	size_t source_category = escrow->move_resource_category;
	if(ret == 0 && source_account && !resource_account_try_get(source_account))
		panic("capability: escrow source account lost");
	ranked_spinlock_release(&capability_derivation_lock, flags);
	if(ret != 0) return ret;
	ret = capability_prepare_slots(target_table, count);
	resource_account_transfer_ticket_t ticket = {0};
	if(ret == 0 && move_count && (source_account
			|| target_table->resource_account)) {
		if(source_account && target_table->resource_account
				&& source_category != target_table->resource_category) ret = -EINVAL;
		else ret = resource_account_transfer_prepare(&ticket,
			source_account ? source_category : target_table->resource_category,
			move_count, source_account, target_table->resource_account);
	}
	if(source_account) resource_account_release(source_account);
	if(ret != 0) return ret;
	flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_flags = ranked_spinlock_acquire(&target_table->lock);
	bool pin_acquired = false;
	if(escrow->state != CAP_ESCROW_PUBLISHED || escrow->pending.active)
		ret = -ESTALE;
	uint32_t reserved = 0;
	if(ret == 0) {
		cap_escrow_get_locked(escrow);
		pin_acquired = true;
	}
	for(; ret == 0 && reserved < count; reserved++) {
		capability_entry_t *entry;
		uint32_t slot;
		bool charge = escrow->records[reserved].item.mode == CAP_BATCH_COPY;
		ret = capability_reserve_slot_locked(target_table, CAP_SLOT_RESERVED,
			charge, &entry, &slot);
		if(ret != 0) break;
		escrow->handles[reserved] = cap_handle_make(slot, entry->generation);
		entry->reserved_owner = escrow;
		entry->reservation_kind = CAP_RESERVATION_IPC_RECEIVE;
		entry->reserved_index = reserved;
		entry->reservation_charged = charge;
	}
	if(ret != 0) {
		for(uint32_t i = 0; i < reserved; i++) {
			capability_entry_t *entry = capability_entry_at(target_table,
				cap_handle_slot(escrow->handles[i]));
			capability_release_slot_locked(target_table, entry,
				escrow->records[i].item.mode == CAP_BATCH_COPY);
		}
	} else {
		escrow->next_cookie++;
		if(escrow->next_cookie == 0) panic("capability: receive cookie exhausted");
		escrow->active_cookie.value = escrow->next_cookie;
		escrow->target_table = target_table;
		escrow->reservation_count = count;
		escrow->move_transfer = ticket;
		memset(&ticket, 0, sizeof(ticket));
		escrow->state = CAP_ESCROW_RECEIVE_RESERVED;
		*out_cookie = escrow->active_cookie;
		for(uint32_t i = 0; i < count; i++) out_handles[i] = escrow->handles[i];
	}
	ranked_spinlock_release(&target_table->lock, table_flags);
	ranked_spinlock_release(&capability_derivation_lock, flags);
	if(ret != 0) {
		if(pin_acquired) cap_escrow_put(escrow);
		if(ticket.state == RESOURCE_ACCOUNT_TRANSFER_PREPARED)
			resource_account_transfer_abort(&ticket);
	}
	return ret;
}

int cap_escrow_validate_receive(cap_escrow_t *escrow,
		cap_escrow_receive_cookie_t cookie) {
	if(!escrow || cookie.value == 0) return -EINVAL;
	irq_flags_t flags = ranked_spinlock_acquire(&capability_derivation_lock);
	if(escrow->state != CAP_ESCROW_RECEIVE_RESERVED
			|| escrow->active_cookie.value != cookie.value) {
		ranked_spinlock_release(&capability_derivation_lock, flags);
		return -ESTALE;
	}
	capability_table_t *table = escrow->target_table;
	irq_flags_t table_flags = ranked_spinlock_acquire(&table->lock);
	int ret = cap_escrow_reservation_matches_locked(escrow) ? 0 : -ESTALE;
	ranked_spinlock_release(&table->lock, table_flags);
	ranked_spinlock_release(&capability_derivation_lock, flags);
	return ret;
}

static void cap_escrow_abort_reservation_locked(cap_escrow_t *escrow,
		cap_escrow_cleanup_t *cleanup) {
	capability_table_t *table = escrow->target_table;
	if(escrow->state != CAP_ESCROW_RECEIVE_RESERVED || !table)
		panic("capability: invalid receive reservation winner");
	cap_escrow_pending_begin_locked(escrow, cleanup);
	if(escrow->move_transfer.state == RESOURCE_ACCOUNT_TRANSFER_PREPARED) {
		resource_account_transfer_abort_deferred(&escrow->move_transfer);
		escrow->pending.ticket = escrow->move_transfer;
		memset(&escrow->move_transfer, 0, sizeof(escrow->move_transfer));
	}
	for(uint32_t i = 0; i < escrow->reservation_count; i++) {
		capability_entry_t *entry = capability_entry_at(table,
			cap_handle_slot(escrow->handles[i]));
		if(entry && entry->state == CAP_SLOT_RESERVED
				&& entry->reserved_owner == escrow)
			capability_release_slot_locked(table, entry,
				entry->reservation_charged);
		escrow->handles[i] = CAP_HANDLE_INVALID;
	}
	escrow->target_table = NULL;
	escrow->reservation_count = 0;
	escrow->active_cookie.value = 0;
	escrow->state = CAP_ESCROW_PUBLISHED;
	escrow->pending.drop_reservation_pin = true;
}

int cap_escrow_abort_receive(cap_escrow_t *escrow,
		cap_escrow_receive_cookie_t cookie, cap_escrow_cleanup_t *cleanup) {
	if(!escrow || !cleanup || cookie.value == 0) return -EINVAL;
	irq_flags_t flags = ranked_spinlock_acquire(&capability_derivation_lock);
	if(escrow->state != CAP_ESCROW_RECEIVE_RESERVED
			|| escrow->active_cookie.value != cookie.value) {
		ranked_spinlock_release(&capability_derivation_lock, flags);
		return -ESTALE;
	}
	capability_table_t *table = escrow->target_table;
	irq_flags_t table_flags = ranked_spinlock_acquire(&table->lock);
	cap_escrow_abort_reservation_locked(escrow, cleanup);
	ranked_spinlock_release(&table->lock, table_flags);
	ranked_spinlock_release(&capability_derivation_lock, flags);
	return 0;
}

int cap_escrow_install_receive(cap_escrow_t *escrow,
		cap_escrow_receive_cookie_t cookie, capability_precommit_t precommit,
		void *precommit_context, capability_batch_publish_t postcommit,
		void *postcommit_context, cap_escrow_cleanup_t *cleanup) {
	if(!escrow || !postcommit || !cleanup || cookie.value == 0) return -EINVAL;
	irq_flags_t flags = ranked_spinlock_acquire(&capability_derivation_lock);
	if(escrow->state != CAP_ESCROW_RECEIVE_RESERVED
			|| escrow->active_cookie.value != cookie.value) {
		ranked_spinlock_release(&capability_derivation_lock, flags);
		return -ESTALE;
	}
	capability_table_t *table = escrow->target_table;
	irq_flags_t table_flags = ranked_spinlock_acquire(&table->lock);
	int ret = !table->accepting ? -EOBJCLOSED
		: cap_escrow_reservation_matches_locked(escrow) ? 0 : -ESTALE;
	for(uint32_t i = 0; i < escrow->count && ret == 0; i++) {
		capability_node_t *node = escrow->records[i].node;
		if(!node || node->location != CAP_NODE_ESCROW
				|| node->escrow_owner != escrow || node->escrow_index != i)
			ret = -EKEYREVOKED;
	}
	if(ret == 0 && escrow->revoked) ret = -EKEYREVOKED;
	if(ret == 0 && precommit) {
		ret = precommit(precommit_context);
		if(ret > 0) ret = -EIO;
	}
	if(ret == 0) {
		cap_escrow_pending_begin_locked(escrow, cleanup);
		if(escrow->move_transfer.state == RESOURCE_ACCOUNT_TRANSFER_PREPARED) {
			resource_account_transfer_commit_deferred(&escrow->move_transfer);
			escrow->pending.ticket = escrow->move_transfer;
			memset(&escrow->move_transfer, 0, sizeof(escrow->move_transfer));
		}
		for(uint32_t i = 0; i < escrow->count; i++) {
			capability_entry_t *entry = capability_entry_at(table,
				cap_handle_slot(escrow->handles[i]));
			cap_escrow_record_t *record = &escrow->records[i];
			entry->state = CAP_SLOT_OCCUPIED;
			entry->reserved_owner = NULL;
			entry->reservation_kind = CAP_RESERVATION_NONE;
			entry->reserved_index = 0;
			entry->reservation_charged = false;
			capability_node_attach(record->node, table,
				cap_handle_slot(escrow->handles[i]), entry,
				record->item.rights, record->item.flags);
			record->node = NULL;
		}
		escrow->target_table = NULL;
		escrow->reservation_count = 0;
		escrow->active_cookie.value = 0;
		escrow->state = CAP_ESCROW_RETIRED;
		escrow->pending.release_authorities = true;
		escrow->pending.drop_reservation_pin = true;
		if(escrow->move_source_account) {
			escrow->pending.source_account = escrow->move_source_account;
			escrow->pending.source_category = escrow->move_resource_category;
			escrow->pending.source_count = escrow->move_count;
			escrow->pending.release_source = true;
			escrow->move_source_account = NULL;
		}
		postcommit(postcommit_context);
	}
	ranked_spinlock_release(&table->lock, table_flags);
	ranked_spinlock_release(&capability_derivation_lock, flags);
	return ret;
}

void cap_escrow_discard(cap_escrow_t *escrow,
		cap_escrow_cleanup_t *cleanup) {
	if(!escrow || !cleanup) return;
	irq_flags_t flags = ranked_spinlock_acquire(&capability_derivation_lock);
	if(escrow->state == CAP_ESCROW_RETIRED) {
		ranked_spinlock_release(&capability_derivation_lock, flags);
		return;
	}
	if(escrow->state == CAP_ESCROW_RECEIVE_RESERVED) {
		capability_table_t *table = escrow->target_table;
		irq_flags_t table_flags = ranked_spinlock_acquire(&table->lock);
		cap_escrow_abort_reservation_locked(escrow, cleanup);
		ranked_spinlock_release(&table->lock, table_flags);
	}
	if(escrow->state == CAP_ESCROW_PUBLISHED) {
		cap_escrow_pending_begin_locked(escrow, cleanup);
		for(uint32_t i = 0; i < escrow->count; i++) {
			capability_node_t *node = escrow->records[i].node;
			if(!node || node->location != CAP_NODE_ESCROW
					|| node->escrow_owner != escrow) continue;
			node->location = CAP_NODE_NOWHERE;
			node->escrow_owner = NULL;
			escrow->records[i].node = NULL;
			capability_node_schedule_prune(node, &escrow->pending.nodes);
		}
		escrow->state = CAP_ESCROW_RETIRED;
		escrow->pending.release_authorities = true;
		if(escrow->move_source_account) {
			escrow->pending.source_account = escrow->move_source_account;
			escrow->pending.source_category = escrow->move_resource_category;
			escrow->pending.source_count = escrow->move_count;
			escrow->pending.debit_source = true;
			escrow->pending.release_source = true;
			escrow->move_source_account = NULL;
		}
	}
	ranked_spinlock_release(&capability_derivation_lock, flags);
}

static uint32_t capability_publication_collect_tables(
		capability_publication_transaction_t *transaction,
		capability_table_t *tables[CAP_PUBLICATION_MAX_TABLES]) {
	uint32_t count = 0;
	for(uint32_t i = 0; i < transaction->install_count
			+ transaction->future_count; i++) {
		capability_table_t *table = i < transaction->install_count
			? transaction->installs[i].table
			: transaction->future_tables[i - transaction->install_count];
		bool found = false;
		for(uint32_t j = 0; j < count; j++)
			if(tables[j] == table) found = true;
		if(found) continue;
		if(count >= CAP_PUBLICATION_MAX_TABLES) return UINT32_MAX;
		tables[count++] = table;
	}
	if(transaction->consume.present) {
		capability_table_t *table = transaction->consume.table;
		bool found = false;
		for(uint32_t j = 0; j < count; j++)
			if(tables[j] == table) found = true;
		if(!found) {
			if(count >= CAP_PUBLICATION_MAX_TABLES) return UINT32_MAX;
			tables[count++] = table;
		}
	}
	if(count == 2 && (uintptr_t)tables[0] > (uintptr_t)tables[1]) {
		capability_table_t *swap = tables[0];
		tables[0] = tables[1];
		tables[1] = swap;
	}
	return count;
}

static void capability_publication_lock_tables(capability_table_t **tables,
		uint32_t count, irq_flags_t *irq_flags) {
	for(uint32_t i = 0; i < count; i++)
		irq_flags[i] = ranked_spinlock_acquire(&tables[i]->lock);
}

static void capability_publication_unlock_tables(capability_table_t **tables,
		uint32_t count, irq_flags_t *irq_flags) {
	while(count != 0) {
		count--;
		ranked_spinlock_release(&tables[count]->lock, irq_flags[count]);
	}
}

static void capability_publication_abort_transaction_locked(
		capability_publication_transaction_t *transaction,
		int terminal_error, capability_publication_cleanup_t *cleanup) {
	capability_table_t *tables[CAP_PUBLICATION_MAX_TABLES] = {0};
	uint32_t table_count = capability_publication_collect_tables(transaction,
		tables);
	if(table_count == UINT32_MAX)
		panic("capability: invalid publication table set");
	transaction->state = CAP_PUBLICATION_ABORTED;
	irq_flags_t table_irq_flags[CAP_PUBLICATION_MAX_TABLES] = {0};
	capability_publication_lock_tables(tables, table_count, table_irq_flags);
	for(uint32_t i = 0; i < transaction->install_count; i++) {
		capability_publication_install_t *install = &transaction->installs[i];
		capability_entry_t *entry = capability_entry_at(install->table,
			cap_handle_slot(install->handle));
		void *expected_owner = install->adopted
			? (void *)transaction->adopted_set : (void *)transaction;
		if(entry && entry->state == CAP_SLOT_RESERVED
				&& entry->generation == cap_handle_generation(install->handle)
				&& entry->reserved_owner == expected_owner)
			capability_tombstone_slot_locked(install->table, entry,
				terminal_error, true);
	}
	for(uint32_t i = 0; i < transaction->future_count; i++) {
		capability_publication_reservation_t *reservation
			= &transaction->future_set->reservations[i];
		capability_entry_t *entry = capability_entry_at(reservation->table,
			cap_handle_slot(reservation->handle));
		if(entry && entry->state == CAP_SLOT_RESERVED
				&& entry->generation == cap_handle_generation(reservation->handle)
				&& entry->reserved_owner == transaction)
			capability_tombstone_slot_locked(reservation->table, entry,
				terminal_error, true);
	}
	if(transaction->consume.admitted_node) {
		capability_publication_consume_t *consume = &transaction->consume;
		capability_entry_t *entry = capability_entry_at(consume->table,
			cap_handle_slot(consume->handle));
		if(entry && entry->state == CAP_SLOT_RESERVED
				&& entry->generation == cap_handle_generation(consume->handle)
				&& entry->reserved_owner == transaction
				&& entry->reservation_kind
					== CAP_RESERVATION_PUBLICATION_TRANSACTION) {
			capability_dependency_complete_locked(consume->admitted_node,
				terminal_error, &cleanup->completed_dependencies);
			capability_tombstone_slot_locked(consume->table, entry,
				terminal_error, true);
			consume->admitted_node->location = CAP_NODE_NOWHERE;
			consume->admitted_node->table = NULL;
			capability_node_schedule_prune(consume->admitted_node,
				&cleanup->nodes);
			consume->admitted_node = NULL;
		}
	}
	if(transaction->future_set) {
		capability_publication_cleanup_add_terminal(cleanup,
			transaction->future_set, terminal_error);
		transaction->future_set->count = transaction->future_count;
		transaction->future_set->state = CAP_PUBLICATION_RESERVATION_ABORTED;
		transaction->future_set->terminal_error = terminal_error;
		transaction->future_set->owner = NULL;
	}
	if(transaction->adopted_set
			&& transaction->adopted_set->owner == transaction) {
		capability_publication_cleanup_add_terminal(cleanup,
			transaction->adopted_set, terminal_error);
		transaction->adopted_set->state
			= CAP_PUBLICATION_RESERVATION_ABORTED;
		transaction->adopted_set->terminal_error = terminal_error;
		transaction->adopted_set->owner = NULL;
	}
	for(uint32_t i = 0; i < transaction->install_count; i++) {
		capability_node_t *node = transaction->installs[i].prepared_root;
		if(!node) continue;
		transaction->installs[i].prepared_root = NULL;
		if(cleanup) list_append(&cleanup->nodes, &node->cleanup_node);
	}
	if(transaction->consume.authority_retained) {
		if(cleanup) cleanup->consume_object = transaction->consume.authority.object;
		transaction->consume.authority = (capability_authority_ref_t){0};
		transaction->consume.authority_retained = false;
		transaction->consume.expected_derivation = 0;
	}
	capability_publication_unlock_tables(tables, table_count, table_irq_flags);
}

static uint32_t capability_publication_reservation_tables(
		capability_publication_reservation_set_t *set,
		capability_table_t *tables[CAP_PUBLICATION_MAX_TABLES]) {
	uint32_t count = 0;
	for(uint32_t i = 0; i < set->count; i++) {
		capability_table_t *table = set->reservations[i].table;
		bool found = false;
		for(uint32_t j = 0; j < count; j++)
			if(tables[j] == table) found = true;
		if(found) continue;
		if(count >= CAP_PUBLICATION_MAX_TABLES) return UINT32_MAX;
		tables[count++] = table;
	}
	if(count == 2 && (uintptr_t)tables[0] > (uintptr_t)tables[1]) {
		capability_table_t *swap = tables[0];
		tables[0] = tables[1];
		tables[1] = swap;
	}
	return count;
}

static void capability_publication_abort_set_locked(
		capability_publication_reservation_set_t *set, int terminal_error,
		capability_publication_cleanup_t *cleanup) {
	capability_table_t *tables[CAP_PUBLICATION_MAX_TABLES] = {0};
	uint32_t table_count = capability_publication_reservation_tables(set,
		tables);
	if(table_count == UINT32_MAX)
		panic("capability: invalid publication reservation table set");
	set->state = CAP_PUBLICATION_RESERVATION_ABORTED;
	set->terminal_error = terminal_error;
	capability_publication_cleanup_add_terminal(cleanup, set, terminal_error);
	capability_publication_transaction_t *adopter = set->owner;
	set->owner = NULL;
	irq_flags_t table_irq_flags[CAP_PUBLICATION_MAX_TABLES] = {0};
	capability_publication_lock_tables(tables, table_count, table_irq_flags);
	for(uint32_t i = 0; i < set->count; i++) {
		capability_publication_reservation_t *reservation = &set->reservations[i];
		capability_entry_t *entry = capability_entry_at(reservation->table,
			cap_handle_slot(reservation->handle));
		if(entry && entry->state == CAP_SLOT_RESERVED
				&& entry->generation == cap_handle_generation(reservation->handle)
				&& entry->reserved_owner == set
				&& entry->reservation_kind == CAP_RESERVATION_PUBLICATION_SET)
			capability_tombstone_slot_locked(reservation->table, entry,
				terminal_error, true);
	}
	capability_publication_unlock_tables(tables, table_count, table_irq_flags);
	if(adopter && (adopter->state == CAP_PUBLICATION_PREPARED
			|| adopter->state == CAP_PUBLICATION_ADMITTED))
		capability_publication_abort_transaction_locked(adopter,
			terminal_error, cleanup);
}

void capability_publication_reservation_set_init(
		capability_publication_reservation_set_t *set) {
	if(!set) return;
	memset(set, 0, sizeof(*set));
}

void capability_publication_reservation_set_set_terminal(
		capability_publication_reservation_set_t *set,
		capability_publication_terminal_t terminal, void *context) {
	if(!set || set->state != CAP_PUBLICATION_RESERVATION_EMPTY) return;
	set->terminal = terminal;
	set->terminal_context = context;
}

void capability_publication_init(
		capability_publication_transaction_t *transaction) {
	if(!transaction) return;
	memset(transaction, 0, sizeof(*transaction));
	transaction->state = CAP_PUBLICATION_BUILDING;
}

int capability_publication_add_install(
		capability_publication_transaction_t *transaction,
		capability_table_t *table, kobject_t *object, uint64_t rights,
		uint32_t flags) {
	if(!transaction || transaction->state != CAP_PUBLICATION_BUILDING
			|| !table || !object || rights == 0
			|| (flags & ~CAP_ENTRY_FLAGS_MASK)
			|| transaction->install_count >= CAP_PUBLICATION_MAX_INSTALLS)
		return -EINVAL;
	capability_publication_install_t *install
		= &transaction->installs[transaction->install_count++];
	install->table = table;
	install->object = object;
	install->rights = rights;
	install->flags = flags;
	return 0;
}

int capability_publication_add_dependent_install(
		capability_publication_transaction_t *transaction,
		capability_table_t *table, kobject_t *object, uint64_t rights,
		uint32_t flags, capability_dependency_t *dependency,
		capability_dependency_wake_t wake, void *wake_context) {
	if(!capability_dependency_available(dependency) || !wake) return -EINVAL;
	for(uint32_t i = 0; transaction && i < transaction->install_count; i++)
		if(transaction->installs[i].dependency == dependency) return -EEXIST;
	int ret = capability_publication_add_install(transaction, table, object,
		rights, flags);
	if(ret != 0) return ret;
	capability_publication_install_t *install
		= &transaction->installs[transaction->install_count - 1];
	install->dependency = dependency;
	install->dependency_wake = wake;
	install->dependency_wake_context = wake_context;
	return 0;
}

int capability_publication_add_consume(
		capability_publication_transaction_t *transaction,
		capability_table_t *table, cap_handle_t handle,
		kobject_type_t expected_type, uint64_t required_rights,
		const capability_authority_ref_t *authority) {
	if(!transaction || transaction->state != CAP_PUBLICATION_BUILDING
			|| transaction->consume.present || !table
			|| handle == CAP_HANDLE_INVALID || required_rights == 0)
		return -EINVAL;
	transaction->consume = (capability_publication_consume_t) {
		.table = table,
		.handle = handle,
		.expected_type = expected_type,
		.required_rights = required_rights,
		.present = true,
	};
	if(authority) transaction->consume.authority = *authority;
	return 0;
}

int capability_publication_adopt(
		capability_publication_transaction_t *transaction,
		capability_publication_reservation_set_t *set) {
	if(!transaction || transaction->state != CAP_PUBLICATION_BUILDING
			|| !set || set->state != CAP_PUBLICATION_RESERVATION_PREPARED
			|| set->owner || transaction->adopted_set)
		return -EINVAL;
	transaction->adopted_set = set;
	return 0;
}

int capability_publication_add_adopted_install(
		capability_publication_transaction_t *transaction,
		capability_publication_tag_t tag, kobject_t *object, uint64_t rights,
		uint32_t flags) {
	if(!transaction || transaction->state != CAP_PUBLICATION_BUILDING
			|| !transaction->adopted_set || tag == 0 || !object || rights == 0
			|| (flags & ~CAP_ENTRY_FLAGS_MASK)
			|| transaction->install_count >= CAP_PUBLICATION_MAX_INSTALLS)
		return -EINVAL;
	for(uint32_t i = 0; i < transaction->install_count; i++)
		if(transaction->installs[i].adopted
				&& transaction->installs[i].adopted_tag == tag)
			return -EEXIST;
	capability_publication_reservation_t *reservation = NULL;
	for(uint32_t i = 0; i < transaction->adopted_set->count; i++)
		if(transaction->adopted_set->reservations[i].tag == tag)
			reservation = &transaction->adopted_set->reservations[i];
	if(!reservation) return -ENOENT;
	capability_publication_install_t *install
		= &transaction->installs[transaction->install_count++];
	install->table = reservation->table;
	install->handle = reservation->handle;
	install->object = object;
	install->rights = rights;
	install->flags = flags;
	install->adopted_tag = tag;
	install->adopted = true;
	return 0;
}

int capability_publication_add_future(
		capability_publication_transaction_t *transaction,
		capability_publication_reservation_set_t *set,
		capability_table_t *table, capability_publication_tag_t tag) {
	if(!transaction || transaction->state != CAP_PUBLICATION_BUILDING
			|| !set || !table || tag == 0
			|| transaction->future_count >= CAP_PUBLICATION_MAX_RESERVATIONS
			|| (transaction->future_set && transaction->future_set != set))
		return -EINVAL;
	for(uint32_t i = 0; i < transaction->future_count; i++)
		if(transaction->future_tags[i] == tag) return -EEXIST;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(set->state != CAP_PUBLICATION_RESERVATION_EMPTY
			&& (set->state != CAP_PUBLICATION_RESERVATION_BUILDING
				|| set->owner != transaction)) {
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		return -EINVAL;
	}
	if(set->state == CAP_PUBLICATION_RESERVATION_EMPTY) {
		set->state = CAP_PUBLICATION_RESERVATION_BUILDING;
		set->owner = transaction;
	}
	ranked_spinlock_release(&capability_derivation_lock,
		derivation_irq_flags);
	transaction->future_set = set;
	transaction->future_tables[transaction->future_count] = table;
	transaction->future_tags[transaction->future_count++] = tag;
	return 0;
}

static void capability_publication_reset_building_set(
		capability_publication_transaction_t *transaction) {
	if(!transaction->future_set) return;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(transaction->future_set->state == CAP_PUBLICATION_RESERVATION_BUILDING
			&& transaction->future_set->owner == transaction) {
		transaction->future_set->state = CAP_PUBLICATION_RESERVATION_EMPTY;
		transaction->future_set->owner = NULL;
		transaction->future_set->count = 0;
		memset(transaction->future_set->reservations, 0,
			sizeof(transaction->future_set->reservations));
	}
	ranked_spinlock_release(&capability_derivation_lock,
		derivation_irq_flags);
}

static void capability_publication_release_roots(
		capability_publication_transaction_t *transaction) {
	for(uint32_t i = 0; i < transaction->install_count; i++) {
		capability_node_t *node = transaction->installs[i].prepared_root;
		if(!node) continue;
		if(node->object) kobject_put(node->object);
		kfree(node);
		transaction->installs[i].prepared_root = NULL;
	}
	if(transaction->consume.authority_retained)
		capability_authority_ref_release(&transaction->consume.authority);
	transaction->consume.authority_retained = false;
	transaction->consume.expected_derivation = 0;
}

int capability_publication_prepare(
		capability_publication_transaction_t *transaction,
		cap_handle_t install_handles[CAP_PUBLICATION_MAX_INSTALLS],
		cap_handle_t future_handles[CAP_PUBLICATION_MAX_RESERVATIONS]) {
	if(!transaction || transaction->state != CAP_PUBLICATION_BUILDING
			|| !install_handles || !future_handles
			|| (transaction->install_count == 0
				&& transaction->future_count == 0
				&& !transaction->consume.present))
		return -EINVAL;
	for(uint32_t i = 0; i < CAP_PUBLICATION_MAX_INSTALLS; i++)
		install_handles[i] = CAP_HANDLE_INVALID;
	for(uint32_t i = 0; i < CAP_PUBLICATION_MAX_RESERVATIONS; i++)
		future_handles[i] = CAP_HANDLE_INVALID;

	capability_table_t *tables[CAP_PUBLICATION_MAX_TABLES] = {0};
	uint32_t table_count = capability_publication_collect_tables(transaction,
		tables);
	if(table_count == UINT32_MAX) {
		capability_publication_reset_building_set(transaction);
		return -E2BIG;
	}
	for(uint32_t table_index = 0; table_index < table_count; table_index++) {
		uint32_t slots = 0;
		for(uint32_t i = 0; i < transaction->install_count; i++)
			if(!transaction->installs[i].adopted
					&& transaction->installs[i].table == tables[table_index])
				slots++;
		for(uint32_t i = 0; i < transaction->future_count; i++)
			if(transaction->future_tables[i] == tables[table_index]) slots++;
		int ret = capability_prepare_slots(tables[table_index], slots);
		if(ret != 0) {
			capability_publication_reset_building_set(transaction);
			return ret;
		}
	}

	for(uint32_t i = 0; i < transaction->install_count; i++) {
		capability_node_t *node = capability_node_allocate();
		if(!node || !kobject_try_get_live(transaction->installs[i].object)) {
			if(node) kfree(node);
			capability_publication_release_roots(transaction);
			capability_publication_reset_building_set(transaction);
			return node ? -EOBJCLOSED : -ENOMEM;
		}
		node->object = transaction->installs[i].object;
		node->authority_root = node;
		node->authority_nodes = 1;
		transaction->installs[i].prepared_root = node;
	}

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	irq_flags_t table_irq_flags[CAP_PUBLICATION_MAX_TABLES] = {0};
	capability_publication_lock_tables(tables, table_count, table_irq_flags);
	int ret = 0;
	if(transaction->consume.present) {
		capability_publication_consume_t *consume = &transaction->consume;
		capability_entry_t *entry = capability_entry_at(consume->table,
			cap_handle_slot(consume->handle));
		ret = capability_entry_validate(entry,
			cap_handle_generation(consume->handle));
		if(ret == 0 && entry->object->type != consume->expected_type)
			ret = -EINVAL;
		if(ret == 0 && (consume->required_rights & ~entry->rights))
			ret = -EPERM;
		if(ret == 0 && consume->authority.object
				&& (entry->object != consume->authority.object
					|| entry->derivation->authority_incarnation
						!= consume->authority.incarnation))
			ret = -EKEYREVOKED;
		if(ret == 0 && !kobject_try_get(entry->object)) ret = -EOBJCLOSED;
		if(ret == 0) {
			consume->authority.object = entry->object;
			consume->authority.incarnation
				= entry->derivation->authority_incarnation;
			consume->authority_retained = true;
			consume->expected_derivation = (uintptr_t)entry->derivation;
		}
	}
	if(ret == 0 && transaction->adopted_set
			&& (transaction->adopted_set->state
				!= CAP_PUBLICATION_RESERVATION_PREPARED
				|| transaction->adopted_set->owner))
		ret = -ESTALE;
	if(ret == 0 && transaction->future_set
			&& (transaction->future_set->state
				!= CAP_PUBLICATION_RESERVATION_BUILDING
				|| transaction->future_set->owner != transaction))
		ret = -ESTALE;
	if(ret == 0 && transaction->adopted_set) {
		if(transaction->install_count != transaction->adopted_set->count)
			ret = -EINVAL;
		for(uint32_t i = 0; i < transaction->install_count && ret == 0; i++)
			if(!transaction->installs[i].adopted) ret = -EINVAL;
	}
	uint32_t reserved_installs = 0;
	uint32_t reserved_futures = 0;
	for(; ret == 0 && reserved_installs < transaction->install_count;
			reserved_installs++) {
		capability_publication_install_t *install
			= &transaction->installs[reserved_installs];
		if(install->adopted) continue;
		capability_entry_t *entry = NULL;
		uint32_t slot = 0;
		ret = capability_reserve_slot_locked(install->table, CAP_SLOT_RESERVED,
			true, &entry, &slot);
		if(ret != 0) break;
		install->handle = cap_handle_make(slot, entry->generation);
		entry->reserved_owner = transaction;
		entry->reservation_kind = CAP_RESERVATION_PUBLICATION_TRANSACTION;
		entry->reserved_index = reserved_installs;
		entry->reservation_charged = true;
	}
	for(; ret == 0 && reserved_futures < transaction->future_count;
			reserved_futures++) {
		capability_table_t *table = transaction->future_tables[reserved_futures];
		capability_entry_t *entry = NULL;
		uint32_t slot = 0;
		ret = capability_reserve_slot_locked(table, CAP_SLOT_RESERVED, true,
			&entry, &slot);
		if(ret != 0) break;
		transaction->future_set->reservations[reserved_futures]
			= (capability_publication_reservation_t) {
				.table = table,
				.handle = cap_handle_make(slot, entry->generation),
				.tag = transaction->future_tags[reserved_futures],
			};
		entry->reserved_owner = transaction;
		entry->reservation_kind = CAP_RESERVATION_PUBLICATION_TRANSACTION;
		entry->reserved_index = transaction->install_count + reserved_futures;
		entry->reservation_charged = true;
	}
	if(ret != 0) {
		for(uint32_t i = 0; i < reserved_installs; i++) {
			if(transaction->installs[i].adopted) continue;
			capability_entry_t *entry = capability_entry_at(
				transaction->installs[i].table,
				cap_handle_slot(transaction->installs[i].handle));
			capability_release_slot_locked(transaction->installs[i].table,
				entry, true);
			transaction->installs[i].handle = CAP_HANDLE_INVALID;
		}
		for(uint32_t i = 0; i < reserved_futures; i++) {
			capability_publication_reservation_t *reservation
				= &transaction->future_set->reservations[i];
			capability_entry_t *entry = capability_entry_at(reservation->table,
				cap_handle_slot(reservation->handle));
			capability_release_slot_locked(reservation->table, entry, true);
			memset(reservation, 0, sizeof(*reservation));
		}
	}
	if(ret == 0) {
		transaction->state = CAP_PUBLICATION_PREPARED;
		if(transaction->adopted_set) {
			transaction->adopted_set->state
				= CAP_PUBLICATION_RESERVATION_ADOPTING;
			transaction->adopted_set->owner = transaction;
		}
	}
	capability_publication_unlock_tables(tables, table_count, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	if(ret != 0) {
		if(transaction->future_set
				&& transaction->future_set->owner == transaction) {
			transaction->future_set->state
				= CAP_PUBLICATION_RESERVATION_EMPTY;
			transaction->future_set->owner = NULL;
			transaction->future_set->count = 0;
		}
		capability_publication_release_roots(transaction);
		return ret;
	}
	for(uint32_t i = 0; i < transaction->install_count; i++)
		install_handles[i] = transaction->installs[i].handle;
	for(uint32_t i = 0; i < transaction->future_count; i++)
		future_handles[i] = transaction->future_set->reservations[i].handle;
	return 0;
}

int capability_publication_commit(
		capability_publication_transaction_t *transaction,
		capability_batch_publish_t publish, void *context) {
	return capability_publication_commit_phased(transaction, NULL, NULL, publish,
		context);
}

int capability_publication_commit_phased(
		capability_publication_transaction_t *transaction,
		capability_precommit_t precommit, void *precommit_context,
		capability_batch_publish_t postcommit, void *postcommit_context) {
	if(!transaction || !postcommit) return -EINVAL;
	capability_table_t *tables[CAP_PUBLICATION_MAX_TABLES] = {0};
	uint32_t table_count = capability_publication_collect_tables(transaction,
		tables);
	if(table_count == UINT32_MAX) return -E2BIG;
	list_node_t cleanup;
	list_init(&cleanup);
	list_node_t completed_dependencies;
	list_init(&completed_dependencies);
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(transaction->state != CAP_PUBLICATION_PREPARED
			&& transaction->state != CAP_PUBLICATION_ADMITTED) {
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		return -EINVAL;
	}
	transaction->state = CAP_PUBLICATION_COMMITTING;
	irq_flags_t table_irq_flags[CAP_PUBLICATION_MAX_TABLES] = {0};
	capability_publication_lock_tables(tables, table_count, table_irq_flags);
	int ret = 0;
	for(uint32_t i = 0; i < table_count; i++)
		if(!tables[i]->accepting) ret = -EOBJCLOSED;
	if(ret == 0 && transaction->consume.present
			&& !transaction->consume.admitted_node) {
		capability_publication_consume_t *consume = &transaction->consume;
		capability_entry_t *entry = capability_entry_at(consume->table,
			cap_handle_slot(consume->handle));
		ret = capability_entry_validate(entry,
			cap_handle_generation(consume->handle));
		if(ret == 0 && entry->object->type != consume->expected_type)
			ret = -EINVAL;
		if(ret == 0 && (consume->required_rights & ~entry->rights))
			ret = -EPERM;
		if(ret == 0 && ((uintptr_t)entry->derivation
				!= consume->expected_derivation
				|| entry->object != consume->authority.object
				|| entry->derivation->authority_incarnation
					!= consume->authority.incarnation))
			ret = -EKEYREVOKED;
	}
	if(ret == 0 && transaction->adopted_set
			&& (transaction->adopted_set->state
				!= CAP_PUBLICATION_RESERVATION_ADOPTING
				|| transaction->adopted_set->owner != transaction))
		ret = -ESTALE;
	for(uint32_t i = 0; i < transaction->install_count && ret == 0; i++) {
		capability_publication_install_t *install = &transaction->installs[i];
		if(install->dependency
				&& !capability_dependency_available(install->dependency)) {
			ret = -ESTALE;
			break;
		}
		for(uint32_t prior = 0; prior < i; prior++)
			if(install->dependency
					&& transaction->installs[prior].dependency
						== install->dependency) {
				ret = -ESTALE;
				break;
			}
		if(ret != 0) break;
		capability_entry_t *entry = capability_entry_at(install->table,
			cap_handle_slot(install->handle));
		void *expected_owner = install->adopted
			? (void *)transaction->adopted_set : (void *)transaction;
		capability_reservation_kind_t expected_kind = install->adopted
			? CAP_RESERVATION_PUBLICATION_SET
			: CAP_RESERVATION_PUBLICATION_TRANSACTION;
		if(!entry || entry->state != CAP_SLOT_RESERVED
				|| entry->generation != cap_handle_generation(install->handle)
				|| entry->reserved_owner != expected_owner
				|| entry->reservation_kind != expected_kind)
			ret = -ESTALE;
	}
	for(uint32_t i = 0; i < transaction->future_count && ret == 0; i++) {
		capability_publication_reservation_t *reservation
			= &transaction->future_set->reservations[i];
		capability_entry_t *entry = capability_entry_at(reservation->table,
			cap_handle_slot(reservation->handle));
		if(!entry || entry->state != CAP_SLOT_RESERVED
				|| entry->generation != cap_handle_generation(reservation->handle)
				|| entry->reserved_owner != transaction
				|| entry->reservation_kind
					!= CAP_RESERVATION_PUBLICATION_TRANSACTION
				|| entry->reserved_index != transaction->install_count + i)
			ret = -ESTALE;
	}
	if(ret == 0 && precommit) {
		ret = precommit(precommit_context);
		if(ret > 0) ret = -EIO;
	}
	if(ret == 0) {
		for(uint32_t i = 0; i < transaction->install_count; i++) {
			capability_publication_install_t *install = &transaction->installs[i];
			capability_entry_t *entry = capability_entry_at(install->table,
				cap_handle_slot(install->handle));
			capability_node_t *node = install->prepared_root;
			node->authority_incarnation = capability_next_authority_incarnation++;
			if(node->authority_incarnation == 0)
				panic("capability: authority incarnation exhausted");
			entry->state = CAP_SLOT_OCCUPIED;
			capability_node_attach(node, install->table,
				cap_handle_slot(install->handle), entry, install->rights,
				install->flags);
			capability_publication_attach_dependency_locked(install, node);
			entry->reserved_owner = NULL;
			entry->reservation_kind = CAP_RESERVATION_NONE;
			install->prepared_root = NULL;
		}
		if(transaction->adopted_set)
			transaction->adopted_set->state
				= CAP_PUBLICATION_RESERVATION_ADOPTED;
		if(transaction->adopted_set)
			transaction->adopted_set->owner = NULL;
		if(transaction->consume.present) {
			capability_publication_consume_t *consume = &transaction->consume;
			capability_entry_t *entry = capability_entry_at(consume->table,
				cap_handle_slot(consume->handle));
			capability_node_t *node = consume->admitted_node
				? consume->admitted_node : entry->derivation;
			capability_dependency_complete_locked(node, -ESTALE,
				&completed_dependencies);
			node->location = CAP_NODE_NOWHERE;
			node->table = NULL;
			capability_tombstone_slot_locked(consume->table, entry, -ESTALE,
				true);
			capability_node_schedule_prune(node, &cleanup);
			consume->admitted_node = NULL;
		}
		if(transaction->future_count != 0) {
			transaction->future_set->count = transaction->future_count;
			transaction->future_set->state = CAP_PUBLICATION_RESERVATION_PREPARED;
			transaction->future_set->owner = NULL;
			for(uint32_t i = 0; i < transaction->future_count; i++) {
				capability_publication_reservation_t *reservation
					= &transaction->future_set->reservations[i];
				capability_entry_t *entry = capability_entry_at(reservation->table,
					cap_handle_slot(reservation->handle));
				entry->reserved_owner = transaction->future_set;
				entry->reservation_kind = CAP_RESERVATION_PUBLICATION_SET;
				entry->reserved_index = i;
			}
		}
		transaction->state = CAP_PUBLICATION_COMMITTED;
		postcommit(postcommit_context);
		capability_publication_unlock_tables(tables, table_count,
			table_irq_flags);
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		capability_dependency_wake_completed(&completed_dependencies);
		capability_cleanup_nodes(&cleanup);
		if(transaction->consume.authority_retained)
			capability_authority_ref_release(&transaction->consume.authority);
		transaction->consume.authority_retained = false;
		return 0;
	} else {
		transaction->state = transaction->consume.admitted_node
			? CAP_PUBLICATION_ADMITTED : CAP_PUBLICATION_PREPARED;
	}
	capability_publication_unlock_tables(tables, table_count, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	return ret;
}

int capability_publication_admit(
		capability_publication_transaction_t *transaction,
		capability_batch_publish_t publish, void *context) {
	if(!transaction || !publish || !transaction->consume.present
			|| !transaction->adopted_set || transaction->future_set)
		return -EINVAL;
	capability_table_t *tables[CAP_PUBLICATION_MAX_TABLES] = {0};
	uint32_t table_count = capability_publication_collect_tables(transaction,
		tables);
	if(table_count == UINT32_MAX) return -E2BIG;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(transaction->state != CAP_PUBLICATION_PREPARED) {
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		return transaction->state == CAP_PUBLICATION_ADMITTED
			? -EINPROGRESS : -EINVAL;
	}
	irq_flags_t table_irq_flags[CAP_PUBLICATION_MAX_TABLES] = {0};
	capability_publication_lock_tables(tables, table_count, table_irq_flags);
	int ret = 0;
	for(uint32_t i = 0; i < table_count; i++)
		if(!tables[i]->accepting) ret = -EOBJCLOSED;
	capability_publication_consume_t *consume = &transaction->consume;
	capability_entry_t *entry = capability_entry_at(consume->table,
		cap_handle_slot(consume->handle));
	if(ret == 0) ret = capability_entry_validate(entry,
		cap_handle_generation(consume->handle));
	if(ret == 0 && (entry->object->type != consume->expected_type
			|| (consume->required_rights & ~entry->rights)))
		ret = entry->object->type != consume->expected_type ? -EINVAL : -EPERM;
	if(ret == 0 && ((uintptr_t)entry->derivation
			!= consume->expected_derivation
			|| entry->object != consume->authority.object
			|| entry->derivation->authority_incarnation
				!= consume->authority.incarnation))
		ret = -EKEYREVOKED;
	if(ret == 0 && (transaction->adopted_set->state
			!= CAP_PUBLICATION_RESERVATION_ADOPTING
			|| transaction->adopted_set->owner != transaction))
		ret = -ESTALE;
	for(uint32_t i = 0; i < transaction->install_count && ret == 0; i++) {
		capability_publication_install_t *install = &transaction->installs[i];
		capability_entry_t *install_entry = capability_entry_at(install->table,
			cap_handle_slot(install->handle));
		if(!install->adopted || !install_entry
				|| install_entry->state != CAP_SLOT_RESERVED
				|| install_entry->generation
					!= cap_handle_generation(install->handle)
				|| install_entry->reserved_owner != transaction->adopted_set
				|| install_entry->reservation_kind
					!= CAP_RESERVATION_PUBLICATION_SET)
			ret = -ESTALE;
	}
	if(ret == 0) {
		capability_node_t *node = entry->derivation;
		entry->object = NULL;
		entry->rights = 0;
		entry->flags = 0;
		entry->derivation = NULL;
		entry->state = CAP_SLOT_RESERVED;
		entry->reserved_owner = transaction;
		entry->reservation_kind = CAP_RESERVATION_PUBLICATION_TRANSACTION;
		entry->reserved_index = UINT8_MAX;
		node->location = CAP_NODE_NOWHERE;
		node->table = NULL;
		consume->admitted_node = node;
		transaction->state = CAP_PUBLICATION_ADMITTED;
		publish(context);
	}
	capability_publication_unlock_tables(tables, table_count, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	return ret;
}

void capability_publication_abort_admitted(
		capability_publication_transaction_t *transaction, int terminal_error) {
	if(!transaction || terminal_error >= 0) return;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(transaction->state != CAP_PUBLICATION_ADMITTED) {
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		return;
	}
	capability_publication_cleanup_t cleanup;
	capability_publication_cleanup_init(&cleanup);
	capability_publication_abort_transaction_locked(transaction,
		terminal_error, &cleanup);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	capability_publication_cleanup_finish(&cleanup);
}

void capability_publication_abort(
		capability_publication_transaction_t *transaction, int terminal_error) {
	if(!transaction || terminal_error >= 0) return;
	if(transaction->state == CAP_PUBLICATION_BUILDING) {
		capability_publication_reset_building_set(transaction);
		capability_publication_release_roots(transaction);
		transaction->state = CAP_PUBLICATION_ABORTED;
		return;
	}
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(transaction->state != CAP_PUBLICATION_PREPARED) {
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		return;
	}
	capability_publication_cleanup_t cleanup;
	capability_publication_cleanup_init(&cleanup);
	capability_publication_abort_transaction_locked(transaction,
		terminal_error, &cleanup);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	capability_publication_cleanup_finish(&cleanup);
}

void capability_publication_reservation_set_abort(
		capability_publication_reservation_set_t *set, int terminal_error) {
	if(!set || terminal_error >= 0) return;
	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(
		&capability_derivation_lock);
	if(set->state != CAP_PUBLICATION_RESERVATION_PREPARED) {
		ranked_spinlock_release(&capability_derivation_lock,
			derivation_irq_flags);
		return;
	}
	capability_publication_cleanup_t cleanup;
	capability_publication_cleanup_init(&cleanup);
	capability_publication_abort_set_locked(set, terminal_error, &cleanup);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	capability_publication_cleanup_finish(&cleanup);
}
