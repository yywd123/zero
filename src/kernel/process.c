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
#include <kernel/endpoint.h>
#include <kernel/futex.h>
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

#define PROCESS_ENDPOINT_FIXED_QUOTA (4ULL * MEM_1M)
#define PROCESS_QUEUED_MESSAGE_QUOTA (64ULL * MEM_1M)
#define PROCESS_WAITER_QUOTA 256ULL
#define PROCESS_DEADLINE_QUOTA 256ULL
#define PROCESS_FUTEX_REGISTRATION_QUOTA 256ULL

static volatile uint64_t address_space_next_identity = 1;

static int address_space_allocate_identity(uint64_t *out_identity) {
	uint64_t identity = atomic_load(&address_space_next_identity, ATOMIC_RELAXED);
	while(identity != UINT64_MAX) {
		if(atomic_compare_exchange_weak(&address_space_next_identity, &identity,
				identity + 1, ATOMIC_ACQ_REL, ATOMIC_RELAXED)) {
			*out_identity = identity;
			return 0;
		}
	}
	return -EOVERFLOW;
}

static void process_resource_account_release(resource_account_t *account) {
	kfree(account);
}

static void process_release(kobject_t *base) {
	process_t *process = container_of(base, process_t, object);
	if(process_state_load(process) == PROCESS_INERT
			&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0) {
		if(kobject_begin_close(&process->object) != 0)
			panic("process: failed to close discarded inert process");
		process_state_store(process, PROCESS_DYING);
		address_space_begin_drain(&process->address_space, false);
		endpoint_shutdown_process_owned(process);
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

static void address_space_terminate_futex_waiters(
		address_space_t *address_space) {
	futex_invalidation_batch_t batch;
	futex_invalidation_batch_init(&batch);
	irq_flags_t flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	futex_address_space_invalidate_locked(address_space, USER_VADDR_MIN,
		USER_VADDR_MAX - USER_VADDR_MIN, WAIT_RESULT_THREAD_DEATH, &batch);
	ranked_spinlock_release(&address_space->page_table_lock, flags);
	futex_invalidation_complete(&batch);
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
			/* Syscall paths run with interrupts disabled; keep shootdowns live. */
			paging_service_pending_tlb();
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

int address_space_user_range_stabilize(address_space_t *address_space,
		uintptr_t vaddr, size_t size, uint32_t access,
		address_space_user_range_reservation_t *reservation) {
	if(!address_space || !reservation || access == 0
			|| (access & ~USER_ACCESS_MASK)
			|| !user_vaddr_range_allowed(vaddr, size))
		return -EINVAL;
	memset(reservation, 0, sizeof(*reservation));
	if(!address_space_try_reserve_operation(address_space)) return -EPIPE;
	address_space_exclude_user_return(address_space);

	irq_flags_t flags = ranked_spinlock_acquire(&address_space->page_table_lock);
	uintptr_t page = vaddr & ~MEM_4KMASK;
	uintptr_t last = (vaddr + size - 1) & ~MEM_4KMASK;
	bool valid = true;
	while(1) {
		if(!paging_user_is_accessible(address_space->pgd, page, access)) {
			valid = false;
			break;
		}
		if(page == last) break;
		page += MEM_4K;
	}
	ranked_spinlock_release(&address_space->page_table_lock, flags);
	if(!valid) {
		address_space_allow_user_return(address_space);
		address_space_release_active(address_space);
		return -EFAULT;
	}
	reservation->address_space = address_space;
	reservation->vaddr = vaddr;
	reservation->size = size;
	reservation->active = true;
	return 0;
}

void address_space_user_range_release(
		address_space_user_range_reservation_t *reservation) {
	if(!reservation || !reservation->active || !reservation->address_space)
		return;
	address_space_t *address_space = reservation->address_space;
	reservation->active = false;
	reservation->address_space = NULL;
	address_space_allow_user_return(address_space);
	address_space_release_active(address_space);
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
	ranked_spinlock_init(&process->address_space.futex_range_lock,
		LOCK_RANK_FUTEX_RANGE, "address_space.futex_range");
	kobject_init(&process->object, KOBJECT_TYPE_PROCESS, process_release);
	process_state_store(process, PROCESS_INERT);
	list_init(&process->address_space.mappings);
	list_init(&process->address_space.futex_waiters);
	list_init(&process->threads);
	list_init(&process->owned_endpoints);
	list_init(&process->exit_completion_node);
	list_init(&process->reap_node);
	capability_table_init(&process->capabilities, CAP_TABLE_DEFAULT_QUOTA);
	process->resource_account = kmalloc(sizeof(*process->resource_account), 0);
	if(!process->resource_account) {
		process_state_store(process, PROCESS_DEAD);
		atomic_store(&process->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
		kobject_put(&process->object);
		return -ENOMEM;
	}
	const uint64_t resource_quotas[PROCESS_RESOURCE_CATEGORY_COUNT] = {
		[PROCESS_RESOURCE_ENDPOINT_FIXED] = PROCESS_ENDPOINT_FIXED_QUOTA,
		[PROCESS_RESOURCE_QUEUED_MESSAGE] = PROCESS_QUEUED_MESSAGE_QUOTA,
		[PROCESS_RESOURCE_WAITER] = PROCESS_WAITER_QUOTA,
		[PROCESS_RESOURCE_DEADLINE] = PROCESS_DEADLINE_QUOTA,
		[PROCESS_RESOURCE_FUTEX_REGISTRATION]
			= PROCESS_FUTEX_REGISTRATION_QUOTA,
	};
	if(resource_account_init(process->resource_account, resource_quotas,
			PROCESS_RESOURCE_CATEGORY_COUNT,
			process_resource_account_release) != 0)
		panic("process: invalid resource account policy");
	if(address_space_allocate_identity(&process->address_space.identity) != 0) {
		resource_account_release(process->resource_account);
		process->resource_account = NULL;
		process_state_store(process, PROCESS_DEAD);
		atomic_store(&process->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
		kobject_put(&process->object);
		return -EOVERFLOW;
	}
	process->address_space.pgd = paging_create_pgd();
	process->address_space.owner = process;
	atomic_store(&process->address_space.state, ADDRESS_SPACE_ACTIVE,
		ATOMIC_RELAXED);
	atomic_store(&process->address_space.active_refs, 0, ATOMIC_RELAXED);
	atomic_store(&process->address_space.user_return_gate, 0, ATOMIC_RELAXED);
	if(!process->address_space.pgd) {
		resource_account_release(process->resource_account);
		process->resource_account = NULL;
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

bool process_begin_exit_deferred(process_t *process, int64_t exit_status,
		list_node_t *completions) {
	if(!process || !completions) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&process->state_lock);
	process_state_t state = process_state_load(process);
	if(state != PROCESS_ACTIVE && state != PROCESS_INERT) {
		ranked_spinlock_release(&process->state_lock, irq_flags);
		return false;
	}
	/*
	 * 退出线性化前先关闭 capability 安装。返回后，已在 table lock 下提交的安装
	 * 属于退出前事务；尚未 reserve 的 derive/move/install 会看到 -EPIPE。
	 */
	capability_table_stop_accepting(&process->capabilities);
	if(!kobject_try_get(&process->object))
		panic("process: failed to retain deferred exit completion");
	if(kobject_begin_close(&process->object) != 0)
		panic("process: LIVE state without live kobject lifecycle");
	process->exit_status = exit_status;
	process->exit_completion_pending = true;
	process_state_store(process, PROCESS_DYING);
	address_space_begin_drain(&process->address_space,
		state == PROCESS_ACTIVE);
	ranked_spinlock_release(&process->state_lock, irq_flags);
	list_append(completions, &process->exit_completion_node);
	return true;
}

void process_complete_exit_deferred(list_node_t *completions) {
	if(!completions) return;
	list_node_t *node;
	while((node = list_pop(completions)) != NULL) {
		process_t *process = container_of(node, process_t, exit_completion_node);
		list_init(&process->exit_completion_node);
		address_space_terminate_futex_waiters(&process->address_space);
		endpoint_shutdown_process_owned(process);
		sched_reschedule_all();
		/* Block return only after blocked syscalls have been made runnable. */
		address_space_exclude_user_return(&process->address_space);
		address_space_allow_user_return(&process->address_space);
		irq_flags_t irq_flags = ranked_spinlock_acquire(&process->state_lock);
		if(!process->exit_completion_pending
				|| process_state_load(process) != PROCESS_DYING)
			panic("process: invalid deferred exit completion state=%u pending=%u",
				process_state_load(process), process->exit_completion_pending);
		process->exit_completion_pending = false;
		ranked_spinlock_release(&process->state_lock, irq_flags);
		kobject_put(&process->object);
	}
}

bool process_begin_exit(process_t *process, int64_t exit_status) {
	list_node_t completions;
	list_init(&completions);
	bool claimed = process_begin_exit_deferred(process, exit_status,
		&completions);
	process_complete_exit_deferred(&completions);
	return claimed;
}

int process_finalize_if_quiescent(process_t *process) {
	if(!process) return -EINVAL;
	irq_flags_t state_irq_flags = ranked_spinlock_acquire(&process->state_lock);
	irq_flags_t lifecycle_irq_flags = ranked_spinlock_acquire(
		&process->address_space.lifecycle_lock);
	if(process_state_load(process) != PROCESS_DYING
			|| process->exit_completion_pending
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
	if(!list_empty(&process->owned_endpoints))
		panic("process: finalizing with owned endpoints");
	resource_account_release(process->resource_account);
	process->resource_account = NULL;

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
