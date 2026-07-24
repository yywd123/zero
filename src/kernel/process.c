/*
 * Process 实现 -- 资源和 address space 的容器
 *
 * 职责: process 生命周期（create/start/exit/finalize）与 address space 回收
 *
 * 不变量:
 *   - state_lock 保护 state 转换
 *   - finalize 只在 PROCESS_DYING、thread_count == 0 且 address space
 *     已无 active reference 并进入 QUIESCENT 时允许
 *   - 具体资源对象不挂入 process 私有析构链；capability/mapping 引用统一管理生命周期
 *
 * 详见 doc/learning/process-and-thread.md
 */
#include <kernel/process.h>

#include <mm/kmalloc.h>
#include <mm/ipcbuf.h>
#include <mm/memory_object.h>

#include <kernel/sched.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif

#include <utils/memutils.h>
#include <utils/debug.h>
#include <utils/atomic.h>

static list_node_t process_reaper_queue GLOBAL_LIST_HEAD;
static irq_spinlock_t process_reaper_lock = {0};

#define ADDRESS_SPACE_USER_RETURN_WRITER BIT(31)
#define ADDRESS_SPACE_USER_RETURN_READERS_MASK (ADDRESS_SPACE_USER_RETURN_WRITER - 1)

static void process_release(kobject_t *base) {
	process_t *process = container_of(base, process_t, object);
	if(process_state_load(process) == PROCESS_INERT
			&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0) {
		if(kobject_begin_close(&process->object) != 0)
			panic("process: failed to close discarded inert process");
		process_state_store(process, PROCESS_DYING);
		address_space_begin_drain(&process->address_space, false);
		if(process_finalize_if_quiescent(process) != 0)
			panic("process: failed to discard inert process");
	}
	if(process_state_load(process) != PROCESS_DEAD)
		panic("process: releasing non-dead process state=%u",
			process_state_load(process));
	kfree(process);
}

void address_space_begin_drain(address_space_t *address_space,
		bool was_process_active) {
	if(!address_space) return;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->lifecycle_lock);
	atomic_store(&address_space->state,
		was_process_active ? ADDRESS_SPACE_DRAINING : ADDRESS_SPACE_QUIESCENT,
		ATOMIC_RELEASE);
	ranked_spinlock_release(&address_space->lifecycle_lock, irq_flags);
}

bool address_space_mark_quiescent(address_space_t *address_space) {
	if(!address_space) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->lifecycle_lock);
	address_space_state_t state = address_space_state_load(address_space);
	bool quiescent = state == ADDRESS_SPACE_QUIESCENT;
	if(state == ADDRESS_SPACE_DRAINING
			&& atomic_load(&address_space->active_refs, ATOMIC_ACQUIRE) == 0) {
		atomic_store(&address_space->state, ADDRESS_SPACE_QUIESCENT,
			ATOMIC_RELEASE);
		quiescent = true;
	}
	ranked_spinlock_release(&address_space->lifecycle_lock, irq_flags);
	return quiescent;
}

bool address_space_try_reserve_active(address_space_t *address_space) {
	if(!address_space) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->lifecycle_lock);
	bool reserved = address_space_state_load(address_space)
		== ADDRESS_SPACE_ACTIVE;
	if(reserved)
		atomic_add_fetch(&address_space->active_refs, 1, ATOMIC_RELAXED);
	ranked_spinlock_release(&address_space->lifecycle_lock, irq_flags);
	return reserved;
}

bool address_space_try_reserve_operation(address_space_t *address_space) {
	return address_space_try_reserve_active(address_space);
}

bool address_space_try_reserve_user_return(address_space_t *address_space) {
	if(!address_space) return false;
	uint32_t gate = atomic_load(&address_space->user_return_gate,
		ATOMIC_ACQUIRE);
	while(!(gate & ADDRESS_SPACE_USER_RETURN_WRITER)) {
		if((gate & ADDRESS_SPACE_USER_RETURN_READERS_MASK)
				== ADDRESS_SPACE_USER_RETURN_READERS_MASK)
			panic("address_space: user-return reader overflow");
		uint32_t desired = gate + 1;
		if(atomic_compare_exchange_weak(&address_space->user_return_gate,
				&gate, desired, ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			return true;
	}
	return false;
}

void address_space_release_user_return(address_space_t *address_space) {
	if(!address_space) return;
	uint32_t previous = atomic_fetch_add(&address_space->user_return_gate,
		(uint32_t)-1, ATOMIC_RELEASE);
	if((previous & ADDRESS_SPACE_USER_RETURN_READERS_MASK) == 0)
		panic("address_space: user-return reader underflow");
}

void address_space_exclude_user_return(address_space_t *address_space) {
	if(!address_space) return;
	uint32_t gate = atomic_load(&address_space->user_return_gate,
		ATOMIC_RELAXED);
	while(1) {
		if(gate & ADDRESS_SPACE_USER_RETURN_WRITER) {
			asm volatile("pause");
			gate = atomic_load(&address_space->user_return_gate,
				ATOMIC_RELAXED);
			continue;
		}
		uint32_t desired = gate | ADDRESS_SPACE_USER_RETURN_WRITER;
		if(atomic_compare_exchange_weak(&address_space->user_return_gate,
				&gate, desired, ATOMIC_ACQUIRE, ATOMIC_RELAXED))
			break;
	}
	while(atomic_load(&address_space->user_return_gate, ATOMIC_ACQUIRE)
			& ADDRESS_SPACE_USER_RETURN_READERS_MASK)
		asm volatile("pause");
}

void address_space_allow_user_return(address_space_t *address_space) {
	if(!address_space) return;
	uint32_t previous = atomic_fetch_add(&address_space->user_return_gate,
		(uint32_t)-ADDRESS_SPACE_USER_RETURN_WRITER, ATOMIC_RELEASE);
	if(previous != ADDRESS_SPACE_USER_RETURN_WRITER)
		panic("address_space: invalid user-return writer release gate=%x",
			previous);
}

void address_space_release_active(address_space_t *address_space) {
	if(!address_space) return;
	irq_flags_t irq_flags = ranked_spinlock_acquire(
		&address_space->lifecycle_lock);
	uint32_t references = atomic_load(&address_space->active_refs,
		ATOMIC_RELAXED);
	if(references == 0)
		panic("address_space: active reference underflow");

	bool last = references == 1;
	if(last) {
		process_t *owner = address_space->owner;
		address_space_state_t state = address_space_state_load(address_space);
		if(owner && (state == ADDRESS_SPACE_DRAINING
					|| state == ADDRESS_SPACE_QUIESCENT)
				&& process_state_load(owner) == PROCESS_DYING
				&& atomic_load(&owner->thread_count, ATOMIC_ACQUIRE) == 0) {
			/* 发布零引用前先保证 reaper 持有 process strong reference。 */
			process_retire(owner);
		}
	}

	atomic_store(&address_space->active_refs, references - 1, ATOMIC_RELEASE);
	ranked_spinlock_release(&address_space->lifecycle_lock, irq_flags);
	/* release 返回前 process 可能已被回收，此后不得再访问 address_space。 */
#ifdef QEMU_INTEGRATION_TEST
	if(last) qemu_test_address_space_last_release_hook();
#endif
}

bool address_space_user_access_ok_under_active_ref(address_space_t *address_space,
	uintptr_t vaddr, uint32_t access) {
	if(!address_space || !address_space->pgd) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&address_space->page_table_lock);
	bool allowed = paging_user_is_accessible(address_space->pgd, vaddr, access);
	ranked_spinlock_release(&address_space->page_table_lock, irq_flags);
	return allowed;
}

bool address_space_user_stack_range_ok_under_active_ref(
	address_space_t *address_space,
	uintptr_t vaddr, size_t size) {
	if(!address_space || !address_space->pgd) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&address_space->page_table_lock);
	bool allowed = paging_user_stack_check_range(address_space->pgd, vaddr, size);
	ranked_spinlock_release(&address_space->page_table_lock, irq_flags);
	return allowed;
}

bool address_space_user_access_ok(address_space_t *address_space,
	uintptr_t vaddr, uint32_t access) {
	if(!address_space_try_reserve_operation(address_space)) return false;
	bool allowed = address_space_user_access_ok_under_active_ref(
		address_space, vaddr, access);
	address_space_release_active(address_space);
	return allowed;
}

bool address_space_user_stack_range_ok(address_space_t *address_space,
	uintptr_t vaddr, size_t size) {
	if(!address_space_try_reserve_operation(address_space)) return false;
	bool allowed = address_space_user_stack_range_ok_under_active_ref(
		address_space, vaddr, size);
	address_space_release_active(address_space);
	return allowed;
}

int address_space_translate(address_space_t *address_space, uintptr_t vaddr,
	uintptr_t *out_paddr) {
	if(!address_space || !out_paddr) return -EINVAL;
	*out_paddr = 0;
	if(!address_space_try_reserve_operation(address_space)) return -EPIPE;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&address_space->page_table_lock);
	int ret = paging_translate(address_space->pgd, vaddr, out_paddr);
	ranked_spinlock_release(&address_space->page_table_lock, irq_flags);
	address_space_release_active(address_space);
	return ret;
}

int process_create(process_t **out_process) {
	if(!out_process) return -EINVAL;
	*out_process = NULL;
	process_t *process = kmalloc(sizeof(*process), 0);
	if(!process) return -ENOMEM;

	memset(process, 0, sizeof(*process));
	ranked_spinlock_init(&process->state_lock,
		LOCK_RANK_PROCESS_STATE, "process.state");
	ranked_spinlock_init(&process->address_space.lifecycle_lock,
		LOCK_RANK_ADDRESS_SPACE_LIFECYCLE, "address_space.lifecycle");
	ranked_spinlock_init(&process->address_space.page_table_lock,
		LOCK_RANK_ADDRESS_SPACE, "address_space.page_table");
	kobject_init(&process->object, KOBJECT_TYPE_PROCESS, process_release);
	process_state_store(process, PROCESS_INERT);
	list_init(&process->address_space.mappings);
	list_init(&process->threads);
	list_init(&process->reap_node);
	capability_table_init(&process->capabilities, CAP_TABLE_DEFAULT_QUOTA);
	process->address_space.pgd = paging_create_pgd();
	process->address_space.owner = process;
	atomic_store(&process->address_space.state, ADDRESS_SPACE_ACTIVE,
		ATOMIC_RELAXED);
	atomic_store(&process->address_space.active_refs, 0, ATOMIC_RELAXED);
	atomic_store(&process->address_space.user_return_gate, 0, ATOMIC_RELAXED);
	if(!process->address_space.pgd) {
		atomic_store(&process->address_space.state, ADDRESS_SPACE_DEAD,
			ATOMIC_RELAXED);
		process_state_store(process, PROCESS_DEAD);
		atomic_store(&process->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
		kobject_put(&process->object);
		return -ENOMEM;
	}

	*out_process = process;
	return 0;
}

int process_capability_create(process_t *creator, uint64_t rights,
	uint32_t flags, cap_handle_t *out_handle) {
	if(!creator || !out_handle || rights == 0
			|| (rights & ~CAP_RIGHT_PROCESS_ALL))
		return -EINVAL;
	process_t *process;
	int ret = process_create(&process);
	if(ret != 0) return ret;
	ret = capability_install(&creator->capabilities, &process->object,
		rights, flags, out_handle);
	if(ret != 0) {
		if(kobject_begin_close(&process->object) != 0)
			panic("process: failed to close unpublished process");
		process_state_store(process, PROCESS_DYING);
		address_space_begin_drain(&process->address_space, false);
		process_finalize_if_quiescent(process);
		kobject_put(&process->object);
		return ret;
	}
	/* capability entry 接管 creator 可见引用。 */
	kobject_put(&process->object);
	return 0;
}

int process_capability_lookup(process_t *caller, cap_handle_t handle,
	uint64_t rights, process_t **out_process) {
	if(!caller || !out_process) return -EINVAL;
	*out_process = NULL;
	kobject_t *base;
	int ret = capability_lookup(&caller->capabilities, handle,
		KOBJECT_TYPE_PROCESS, rights, &base);
	if(ret != 0) return ret;
	*out_process = container_of(base, process_t, object);
	return 0;
}

int process_capability_lookup_inspect(process_t *caller, cap_handle_t handle,
	uint64_t rights, process_t **out_process) {
	if(!caller || !out_process) return -EINVAL;
	*out_process = NULL;
	kobject_t *base;
	int ret = capability_lookup_inspect(&caller->capabilities, handle,
		KOBJECT_TYPE_PROCESS, rights, &base);
	if(ret != 0) return ret;
	*out_process = container_of(base, process_t, object);
	return 0;
}

int process_start(process_t *process) {
	if(!process) return -EINVAL;
	return -ENOTSUP;
}

bool process_begin_exit(process_t *process, int64_t exit_status) {
	if(!process) return false;
	address_space_exclude_user_return(&process->address_space);
	irq_flags_t irq_flags = ranked_spinlock_acquire(&process->state_lock);
	process_state_t state = process_state_load(process);
	if(state != PROCESS_ACTIVE && state != PROCESS_INERT) {
		ranked_spinlock_release(&process->state_lock, irq_flags);
		address_space_allow_user_return(&process->address_space);
		return false;
	}
	/*
	 * 退出线性化前先关闭 capability 安装。返回后，已在 table lock 下提交的安装
	 * 属于退出前事务；尚未 reserve 的 derive/move/install 会看到 -EPIPE。
	 */
	capability_table_stop_accepting(&process->capabilities);
	if(kobject_begin_close(&process->object) != 0)
		panic("process: LIVE state without live kobject lifecycle");
	process->exit_status = exit_status;
	process_state_store(process, PROCESS_DYING);
	address_space_begin_drain(&process->address_space,
		state == PROCESS_ACTIVE);
	ranked_spinlock_release(&process->state_lock, irq_flags);
	address_space_allow_user_return(&process->address_space);
	sched_reschedule_all();
	return true;
}

int process_finalize_if_quiescent(process_t *process) {
	if(!process) return -EINVAL;
	irq_flags_t state_irq_flags = ranked_spinlock_acquire(&process->state_lock);
	irq_flags_t lifecycle_irq_flags = ranked_spinlock_acquire(
		&process->address_space.lifecycle_lock);
	if(process_state_load(process) != PROCESS_DYING
			|| atomic_load(&process->thread_count, ATOMIC_ACQUIRE) != 0
			|| atomic_load(&process->address_space.active_refs, ATOMIC_ACQUIRE) != 0
			|| address_space_state_load(&process->address_space)
				!= ADDRESS_SPACE_QUIESCENT) {
		ranked_spinlock_release(&process->address_space.lifecycle_lock,
			lifecycle_irq_flags);
		ranked_spinlock_release(&process->state_lock, state_irq_flags);
		return -EBUSY;
	}
	process_state_store(process, PROCESS_FINALIZING);
	ranked_spinlock_release(&process->address_space.lifecycle_lock,
		lifecycle_irq_flags);
	ranked_spinlock_release(&process->state_lock, state_irq_flags);

	while(1) {
		int ret = memory_object_unmap_address_space_first_quiescent(
			&process->address_space);
		if(ret == -ENOENT) break;
		if(ret == -EINVAL) continue;
		if(ret != 0)
			panic("process: finalizer mapping detach failed ret=%d process=%p "
				"state=%u as=%u mappings_empty=%u",
				ret, (void *)process, process_state_load(process),
				address_space_state_load(&process->address_space),
					list_empty(&process->address_space.mappings));
	}

	capability_table_destroy(&process->capabilities);

	paging_destroy_user_root(process->address_space.pgd);
	state_irq_flags = ranked_spinlock_acquire(&process->state_lock);
	lifecycle_irq_flags = ranked_spinlock_acquire(
		&process->address_space.lifecycle_lock);
	if(process_state_load(process) != PROCESS_FINALIZING
			|| atomic_load(&process->address_space.active_refs,
				ATOMIC_ACQUIRE) != 0)
		panic("process: invalid finalizer ownership process=%p", (void *)process);
	process->address_space.pgd = NULL;
	process->address_space.owner = NULL;
	atomic_store(&process->address_space.state, ADDRESS_SPACE_DEAD,
		ATOMIC_RELEASE);
	process_state_store(process, PROCESS_DEAD);
	atomic_store(&process->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
	ranked_spinlock_release(&process->address_space.lifecycle_lock,
		lifecycle_irq_flags);
	ranked_spinlock_release(&process->state_lock, state_irq_flags);
	return 0;
}

void process_retire(process_t *process) {
	if(!process) return;
	if(!kobject_try_get(&process->object))
		panic("process: failed to retain retire reference");
	irq_flags_t irq_flags = irq_spinlock_acquire(&process_reaper_lock);
	if(process->reap_queued) {
		irq_spinlock_release(&process_reaper_lock, irq_flags);
		kobject_put(&process->object);
		return;
	}
	process->reap_queued = true;
	list_append(&process_reaper_queue, &process->reap_node);
	irq_spinlock_release(&process_reaper_lock, irq_flags);
}

void process_reap(size_t budget) {
	while(budget-- > 0) {
		irq_flags_t irq_flags = irq_spinlock_acquire(&process_reaper_lock);
		list_node_t *node = list_pop(&process_reaper_queue);
		irq_spinlock_release(&process_reaper_lock, irq_flags);
		if(!node) break;
		process_t *process = container_of(node, process_t, reap_node);
		if(process_state_load(process) == PROCESS_DEAD) goto complete;
		if(address_space_state_load(&process->address_space)
				== ADDRESS_SPACE_DRAINING) {
			ipcbuf_detach_address_space(&process->address_space);
			address_space_mark_quiescent(&process->address_space);
		}
		if(process_finalize_if_quiescent(process) == -EBUSY) {
			/* 同步 finalizer 可能在本次检查期间先完成。 */
			if(process_state_load(process) == PROCESS_DEAD) goto complete;
			irq_flags = irq_spinlock_acquire(&process_reaper_lock);
			list_append(&process_reaper_queue, &process->reap_node);
			irq_spinlock_release(&process_reaper_lock, irq_flags);
			continue;
		}

complete:
		irq_flags = irq_spinlock_acquire(&process_reaper_lock);
		process->reap_queued = false;
		irq_spinlock_release(&process_reaper_lock, irq_flags);
		kobject_put(&process->object);
	}
}
