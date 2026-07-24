#include <kernel/console.h>
#include <kernel/log.h>
#include <utils/atomic.h>
#include <utils/debug.h>
#include <utils/list.h>

GLOBAL_LIST_HEAD list_node_t g_console_list;
static irq_spinlock_t console_registry_lock = {0};
static size_t console_count;

static bool console_registered_locked(console_t *target) {
	console_t *con = NULL;
	list_for_each_entry(con, &g_console_list, node) {
		if(con == target) return true;
	}
	return false;
}

int console_register(console_t *con) {
	if(!con || (!con->putc && !con->write)) return -EINVAL;
	irq_flags_t irq_flags = irq_spinlock_acquire(&console_registry_lock);
	if(console_registered_locked(con)) {
		irq_spinlock_release(&console_registry_lock, irq_flags);
		return -EEXIST;
	}
	if(console_count >= CONSOLE_SNAPSHOT_CAPACITY) {
		irq_spinlock_release(&console_registry_lock, irq_flags);
		return -ENOSPC;
	}
	con->lock.lock = 0;
	atomic_store(&con->active_writers, 0, ATOMIC_RELAXED);
	list_append(&g_console_list, &con->node);
	console_count++;
	irq_spinlock_release(&console_registry_lock, irq_flags);
	return 0;
}

int console_unregister(console_t *con) {
	if(!con) return -EINVAL;
	irq_flags_t irq_flags = irq_spinlock_acquire(&console_registry_lock);
	if(!console_registered_locked(con)) {
		irq_spinlock_release(&console_registry_lock, irq_flags);
		return -ENOENT;
	}
	list_remove(&con->node);
	console_count--;
	irq_spinlock_release(&console_registry_lock, irq_flags);

	/* No new snapshot can pin the object after it has been unlinked. */
	while(atomic_load(&con->active_writers, ATOMIC_ACQUIRE) != 0)
		asm volatile("pause");
	return 0;
}

size_t console_snapshot(console_t **consoles, size_t capacity) {
	if(!consoles || capacity == 0) return 0;
	if(capacity > CONSOLE_SNAPSHOT_CAPACITY)
		capacity = CONSOLE_SNAPSHOT_CAPACITY;

	size_t count = 0;
	irq_flags_t irq_flags = irq_spinlock_acquire(&console_registry_lock);
	console_t *con = NULL;
	list_for_each_entry(con, &g_console_list, node) {
		if(count == capacity) break;
		atomic_fetch_add(&con->active_writers, 1, ATOMIC_RELAXED);
		consoles[count++] = con;
	}
	irq_spinlock_release(&console_registry_lock, irq_flags);
	return count;
}

void console_release(console_t *con) {
	if(!con || atomic_sub_fetch(&con->active_writers, 1, ATOMIC_RELEASE) == UINT32_MAX)
		panic("console: release without snapshot pin");
}
