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
 *
 * 详见 doc/learning/capability-and-kobject.md
 */
#include <kernel/capability.h>

#include <mm/kmalloc.h>

#include <utils/atomic.h>
#include <utils/debug.h>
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
	bool attached;
	bool revoked;
} capability_node_t;

static ranked_spinlock_t capability_derivation_lock =
	RANKED_SPINLOCK_INITIALIZER(
		LOCK_RANK_CAP_DERIVATION, "capability.derivation");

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
static int capability_prepare_slot(capability_table_t *table) {
	capability_leaf_t *candidate = NULL;

	while(1) {
		uint32_t missing_root = CAP_TABLE_ROOT_ENTRIES;
		irq_flags_t irq_flags = ranked_spinlock_acquire(&table->lock);
		if(!table->accepting) {
			ranked_spinlock_release(&table->lock, irq_flags);
			if(candidate) kfree(candidate);
			return -EPIPE;
		}
		if(table->occupied >= table->quota) {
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
				capability_entry_t *entry = &leaf->entries[index];
				if(entry->state != CAP_SLOT_FREE) continue;
				if(entry->generation >= CAP_GENERATION_MAX) {
					entry->state = CAP_SLOT_RETIRED;
					continue;
				}
				ranked_spinlock_release(&table->lock, irq_flags);
				if(candidate) kfree(candidate);
				return 0;
			}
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
		if(!table->leaves[missing_root]) {
			table->leaves[missing_root] = candidate;
			candidate = NULL;
		}
		ranked_spinlock_release(&table->lock, irq_flags);
	}
}

static int capability_entry_validate(capability_entry_t *entry,
	uint32_t generation) {
	if(!entry || entry->state == CAP_SLOT_FREE) return -EBADF;
	if(entry->generation != generation || entry->state == CAP_SLOT_RETIRED)
		return -ESTALE;
	if(!entry->object || !entry->derivation)
		return -EKEYREVOKED;
	for(capability_node_t *node = entry->derivation; node; node = node->parent) {
		if(node->revoked) return -EKEYREVOKED;
	}

	return 0;
}

static int capability_reserve_slot_locked(capability_table_t *table,
	capability_entry_t **out_entry, uint32_t *out_slot) {
	if(!table->accepting) return -EPIPE;
	if(table->occupied >= table->quota) return -EDQUOT;

	for(uint32_t scanned = 0; scanned < CAP_TABLE_MAX_SLOTS - 1; scanned++) {
		uint32_t slot = 1 + ((table->allocation_hint + scanned - 1)
			% (CAP_TABLE_MAX_SLOTS - 1));
		capability_entry_t *entry = capability_entry_at(table, slot);
		if(!entry) continue;
		if(entry->state != CAP_SLOT_FREE) continue;

		if(entry->generation >= CAP_GENERATION_MAX) {
			entry->state = CAP_SLOT_RETIRED;
			continue;
		}
		uint32_t generation = entry->generation + 1;

		entry->generation = generation;
		entry->state = CAP_SLOT_OCCUPIED;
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
	capability_entry_t *entry) {
	entry->object = NULL;
	entry->rights = 0;
	entry->flags = 0;
	entry->derivation = NULL;
	entry->state = entry->generation >= CAP_GENERATION_MAX
		? CAP_SLOT_RETIRED : CAP_SLOT_FREE;
	table->occupied--;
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
		ret = -EPIPE;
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
		ret = -EPIPE;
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
	if(parent && parent->depth >= CAP_DERIVATION_MAX_DEPTH) return -ELOOP;

	capability_node_t *node = kmalloc(sizeof(*node), 0);
	if(!node) return -ENOMEM;

	memset(node, 0, sizeof(*node));
	if(!kobject_try_get_live(object)) {
		kfree(node);
		return -EPIPE;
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
	return node;
}

/* 调用者持有 derivation lock；node 的内存已在锁外分配。 */
static int capability_node_initialize(capability_node_t *node,
		kobject_t *object, capability_node_t *parent) {
	if(parent && parent->depth >= CAP_DERIVATION_MAX_DEPTH) return -ELOOP;
	capability_node_t *root = parent ? parent->authority_root : node;
	if(parent && root->authority_nodes >= CAP_AUTHORITY_MAX_NODES)
		return -EDQUOT;
	if(!kobject_try_get_live(object)) return -EPIPE;

	node->object = object;
	node->parent = parent;
	node->depth = parent ? parent->depth + 1 : 0;
	node->authority_root = root;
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
	node->attached = true;
	entry->object = node->object;
	entry->rights = rights;
	entry->flags = flags;
	entry->derivation = node;
}

static void capability_node_schedule_prune(capability_node_t *node,
	list_node_t *cleanup) {
	while(node && !node->attached && list_empty(&node->children)) {
		capability_node_t *parent = node->parent;
		if(parent) list_remove(&node->sibling_node);
		node->parent = NULL;
		capability_node_unaccount(node);
		list_append(cleanup, &node->cleanup_node);
		node = parent;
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
	capability_leaf_t *detached_leaves[CAP_TABLE_ROOT_ENTRIES] = {0};

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);
	table->accepting = false;

	for(uint32_t root = 0; root < CAP_TABLE_ROOT_ENTRIES; root++) {
		capability_leaf_t *leaf = table->leaves[root];
		if(!leaf) continue;
		for(uint32_t index = 0; index < CAP_TABLE_LEAF_ENTRIES; index++) {
			capability_entry_t *entry = &leaf->entries[index];
			if(entry->state != CAP_SLOT_OCCUPIED || !entry->derivation) continue;
			capability_node_t *node = entry->derivation;
			node->attached = false;
			node->table = NULL;
			capability_release_slot_locked(table, entry);
			capability_node_schedule_prune(node, &cleanup);
		}
		detached_leaves[root] = leaf;
		table->leaves[root] = NULL;
	}
	table->occupied = 0;

	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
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
	ret = capability_reserve_slot_locked(table, &entry, &slot);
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
	bool require_live, kobject_t **out_object) {
	if(!table || !out_object || handle == CAP_HANDLE_INVALID
			|| required_rights == 0)
		return -EINVAL;

	*out_object = NULL;

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);

	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));

	if(ret == 0 && entry->object->type != expected_type) ret = -EINVAL;
	if(ret == 0 && (required_rights & ~entry->rights)) ret = -EPERM;
	if(ret == 0 && require_live) {
		if(!kobject_try_get_live(entry->object)) ret = -EPIPE;
	} else if(ret == 0 && !kobject_try_get(entry->object)) {
		ret = -EPIPE;
	}
	if(ret == 0) *out_object = entry->object;

	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	return ret;
}

int capability_lookup(capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	kobject_t **out_object) {
	return capability_lookup_mode(table, handle, expected_type, required_rights,
		true, out_object);
}

int capability_lookup_inspect(capability_table_t *table, cap_handle_t handle,
	kobject_type_t expected_type, uint64_t required_rights,
	kobject_t **out_object) {
	return capability_lookup_mode(table, handle, expected_type, required_rights,
		false, out_object);
}

int capability_close(capability_table_t *table, cap_handle_t handle) {
	if(!table || handle == CAP_HANDLE_INVALID) return -EINVAL;

	list_node_t cleanup;
	list_init(&cleanup);

	irq_flags_t derivation_irq_flags = ranked_spinlock_acquire(&capability_derivation_lock);
	irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);

	capability_entry_t *entry = capability_entry_at(table,
		cap_handle_slot(handle));
	int ret = capability_entry_validate(entry, cap_handle_generation(handle));
	if(ret == 0 && !(entry->rights & CAP_RIGHT_CLOSE)) ret = -EPERM;
	if(ret == 0) {
		capability_node_t *node = entry->derivation;
		node->attached = false;
		node->table = NULL;
		capability_release_slot_locked(table, entry);
		capability_node_schedule_prune(node, &cleanup);
	}

	ranked_spinlock_release(&table->lock, table_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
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
		&target_entry, &target_slot);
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
		&target_entry, &target_slot);
	if(ret == 0) {
		capability_node_t *node = source_entry->derivation;
		capability_release_slot_locked(source_table, source_entry);
		capability_node_attach(node, target_table, target_slot, target_entry,
			rights, flags);
		*out_handle = cap_handle_make(target_slot, target_entry->generation);
	}

	ranked_spinlock_release(&second->lock, second_irq_flags);
	ranked_spinlock_release(&first->lock, first_irq_flags);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);
	return ret;
}

static void capability_revoke_subtree_locked(capability_node_t *node,
	list_node_t *cleanup) {
	while(!list_empty(&node->children)) {
		capability_node_t *child = container_of(node->children.next,
			capability_node_t, sibling_node);
		list_remove(&child->sibling_node);
		child->parent = NULL;
		capability_revoke_subtree_locked(child, cleanup);
	}

	if(node->attached) {
		capability_table_t *table = node->table;
		irq_flags_t table_irq_flags = ranked_spinlock_acquire(&table->lock);
		capability_entry_t *entry = capability_entry_at(table, node->slot);
		if(entry && entry->state == CAP_SLOT_OCCUPIED
				&& entry->derivation == node)
			capability_release_slot_locked(table, entry);
		ranked_spinlock_release(&table->lock, table_irq_flags);
		node->attached = false;
		node->table = NULL;
	}

	capability_node_unaccount(node);
	list_append(cleanup, &node->cleanup_node);
}

int capability_revoke(capability_table_t *table, cap_handle_t handle) {
	if(!table || handle == CAP_HANDLE_INVALID) return -EINVAL;

	list_node_t cleanup;
	list_init(&cleanup);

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
	if(node) capability_revoke_subtree_locked(node, &cleanup);
	ranked_spinlock_release(&capability_derivation_lock, derivation_irq_flags);

	capability_cleanup_nodes(&ancestor_cleanup);
	capability_cleanup_nodes(&cleanup);
	return ret;
}
