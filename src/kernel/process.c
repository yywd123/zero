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
#include <kernel/clocksource.h>
#include <kernel/syscall.h>
#include <kernel/syscall_descriptor.h>
#if !__STDC_HOSTED__
#include <kernel/cpu.h>
#endif
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif

#include <utils/memutils.h>
#include <utils/debug.h>
#include <utils/atomic.h>

static list_node_t process_reaper_queue GLOBAL_LIST_HEAD;
static irq_spinlock_t process_reaper_lock = {0};
#if !__STDC_HOSTED__
static volatile uintptr_t process_reaper_owner;
#endif

#define ADDRESS_SPACE_USER_RETURN_WRITER BIT(31)
#define ADDRESS_SPACE_USER_RETURN_READERS_MASK (ADDRESS_SPACE_USER_RETURN_WRITER - 1)

static volatile uint64_t address_space_next_identity = 1;

typedef struct process_wait_wake_batch {
	process_waiter_t *waiters[PROCESS_MAX_WAITERS];
	uint32_t count;
} process_wait_wake_batch_t;

static void process_exit_record_freeze_locked(process_t *process,
		const process_exit_info_t *info) {
	if(process->exit_record_frozen) {
		process->exit_record.flags |= info->flags
			& (SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE
				| SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_FAULT
				| SYSCALL_PROCESS_EXIT_FLAG_LAST_THREAD
				| SYSCALL_PROCESS_EXIT_FLAG_OWNER_TEARDOWN);
		return;
	}
	process->exit_record = (syscall_process_exit_record_t) {
		.record_size = SYSCALL_PROCESS_EXIT_RECORD_V1_SIZE,
		.record_version = SYSCALL_PROCESS_EXIT_RECORD_VERSION,
		.reason = info->reason,
		.flags = info->flags
			& ~(SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE
				| SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_FAULT),
		.fault_vector = info->fault_vector,
		.status = info->status,
		.process_identity = process->address_space.identity,
		.winning_thread_identity = info->winning_thread_identity,
		.timestamp_ns = clocksource_ns(),
		.fault_address = info->fault_address,
		.fault_instruction_pointer = info->fault_instruction_pointer,
		.audit_cookie = process->audit_cookie,
	};
	process->exit_status = info->status;
	process->exit_record_frozen = true;
}

static void process_waiters_collect(process_t *process,
		process_wait_wake_batch_t *batch) {
	irq_flags_t flags = ranked_spinlock_acquire(&process->wait_lock);
	while(!list_empty(&process->waiters)) {
		if(batch->count == PROCESS_MAX_WAITERS)
			panic("process: waiter count exceeds fixed bound");
		process_waiter_t *waiter = container_of(process->waiters.next,
			process_waiter_t, node);
		list_remove(&waiter->node);
		list_init(&waiter->node);
		waiter->attached = false;
		waiter->process = NULL;
		atomic_add_fetch(&waiter->readers, 1, ATOMIC_RELAXED);
		process->waiter_count--;
		batch->waiters[batch->count++] = waiter;
	}
	ranked_spinlock_release(&process->wait_lock, flags);
}

static void process_waiters_wake(process_wait_wake_batch_t *batch) {
	for(uint32_t i = 0; i < batch->count; i++) {
		process_waiter_t *waiter = batch->waiters[i];
#ifdef QEMU_INTEGRATION_TEST
		qemu_test_formal_wait_callback_hook(false);
#endif
		waiter->wake(waiter->wake_context, WAIT_RESULT_CONDITION);
		atomic_sub_fetch(&waiter->readers, 1, ATOMIC_RELEASE);
	}
}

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

static void process_release(kobject_t *base) {
	process_t *process = container_of(base, process_t, object);
	if(process_state_load(process) == PROCESS_INERT
			&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0) {
		if(kobject_begin_close(&process->object) != 0)
			panic("process: failed to close discarded inert process");
		irq_flags_t flags = ranked_spinlock_acquire(&process->state_lock);
		process_exit_record_freeze_locked(process, &(process_exit_info_t) {
			.reason = SYSCALL_PROCESS_EXIT_REASON_CONSTRUCTION,
			.status = -ECANCELED,
		});
		process_state_store(process, PROCESS_DYING);
		ranked_spinlock_release(&process->state_lock, flags);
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

static int process_create_in_domain_internal(resource_domain_t *domain,
		uint64_t audit_cookie, bool bootstrap_debug_write_authorized,
		process_t **out_process) {
	if(!out_process) return -EINVAL;
	*out_process = NULL;
	if(!domain) return -EINVAL;
	int ret = resource_account_charge(&domain->account, RESOURCE_PROCESSES, 1);
	if(ret != 0) return ret;
	if(!resource_account_try_get(&domain->account)) {
		resource_account_debit(&domain->account, RESOURCE_PROCESSES, 1);
		return -EPIPE;
	}
	process_t *process = kmalloc(sizeof(*process), 0);
	if(!process) {
		resource_account_debit(&domain->account, RESOURCE_PROCESSES, 1);
		resource_account_release(&domain->account);
		return -ENOMEM;
	}

	memset(process, 0, sizeof(*process));
	ranked_spinlock_init(&process->wait_lock,
		LOCK_RANK_WAIT_QUEUE, "process.wait");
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
	list_init(&process->waiters);
	list_init(&process->owned_endpoints);
	list_init(&process->exit_completion_node);
	list_init(&process->reap_node);
	capability_table_init(&process->capabilities, CAP_TABLE_DEFAULT_QUOTA);
	process->resource_account = &domain->account;
	process->audit_cookie = audit_cookie;
	process->bootstrap_debug_write_authorized
		= bootstrap_debug_write_authorized;
	process->process_charge_held = true;
	capability_table_bind_resource_account(&process->capabilities,
		process->resource_account, RESOURCE_CAP_ENTRIES);
	if(address_space_allocate_identity(&process->address_space.identity) != 0) {
		resource_account_debit(process->resource_account, RESOURCE_PROCESSES, 1);
		process->process_charge_held = false;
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
		resource_account_debit(process->resource_account, RESOURCE_PROCESSES, 1);
		process->process_charge_held = false;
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

int process_create_in_domain(resource_domain_t *domain, uint64_t audit_cookie,
		process_t **out_process) {
	return process_create_in_domain_internal(domain, audit_cookie, false,
		out_process);
}

int process_create_production_bootstrap(resource_domain_t *domain,
		uint64_t audit_cookie, process_t **out_process) {
	return process_create_in_domain_internal(domain, audit_cookie, true,
		out_process);
}

int process_create(process_t **out_process) {
	resource_domain_t *root = NULL;
	int ret = resource_domain_create_root(&root);
	if(ret != 0) return ret;
	ret = process_create_in_domain(root, 0, out_process);
	kobject_put(&root->object);
	return ret;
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
		if(!process_begin_exit_info(process, &(process_exit_info_t) {
			.reason = SYSCALL_PROCESS_EXIT_REASON_CONSTRUCTION,
			.status = ret,
		})) panic("process: failed to close unpublished process");
		process_finalize_if_quiescent(process);
		kobject_put(&process->object);
		return ret;
	}
	/* capability entry 接管 creator 可见引用。 */
	kobject_put(&process->object);
	return 0;
}

int64_t process_capability_create_v2_syscall(process_t *creator,
		uintptr_t user_descriptor) {
	syscall_process_create_v2_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_PROCESS_CREATE_V2_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.reserved1 != 0
			|| descriptor.process_policy_flags != 0 || descriptor.rights == 0
			|| (descriptor.rights & ~CAP_RIGHT_PROCESS_ALL)
			|| (descriptor.capability_flags & ~CAP_ENTRY_FLAGS_MASK))
		return -EINVAL;
	if(descriptor.abi_identity != SYSCALL_ABI_IDENTITY_ZERO_NATIVE)
		return -ENOTSUP;
	resource_domain_t *domain = NULL;
	ret = resource_domain_lookup(creator, descriptor.resource_domain,
		CAP_RIGHT_RESOURCE_DOMAIN_CREATE_PROCESS, &domain);
	if(ret != 0) return ret;
	process_t *process = NULL;
	ret = process_create_in_domain(domain, descriptor.audit_cookie, &process);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0) ret = capability_install(&creator->capabilities,
		&process->object, descriptor.rights, descriptor.capability_flags,
		&handle);
	if(ret != 0 && process) {
		if(!process_begin_exit_info(process, &(process_exit_info_t) {
			.reason = SYSCALL_PROCESS_EXIT_REASON_CONSTRUCTION,
			.status = ret,
		})) panic("process: failed to close unpublished V2 process");
		process_finalize_if_quiescent(process);
	}
	if(process) kobject_put(&process->object);
	kobject_put(&domain->object);
	return ret == 0 ? (int64_t)handle : ret;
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

bool process_begin_exit_info_deferred(process_t *process,
		const process_exit_info_t *exit_info, list_node_t *completions) {
	if(!process || !exit_info || !completions) return false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&process->state_lock);
	process_state_t state = process_state_load(process);
	if(state != PROCESS_ACTIVE && state != PROCESS_INERT) {
		if(state == PROCESS_DYING || state == PROCESS_FINALIZING)
			process_exit_record_freeze_locked(process, exit_info);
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
	process_exit_record_freeze_locked(process, exit_info);
	process->exit_completion_pending = true;
	process_state_store(process, PROCESS_DYING);
	address_space_begin_drain(&process->address_space,
		state == PROCESS_ACTIVE);
	ranked_spinlock_release(&process->state_lock, irq_flags);
	list_append(completions, &process->exit_completion_node);
	return true;
}

bool process_begin_exit_deferred(process_t *process, int64_t exit_status,
		list_node_t *completions) {
	return process_begin_exit_info_deferred(process, &(process_exit_info_t) {
		.reason = SYSCALL_PROCESS_EXIT_REASON_TERMINATED,
		.flags = SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE,
		.status = exit_status,
	}, completions);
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
	return process_begin_exit_info(process, &(process_exit_info_t) {
		.reason = SYSCALL_PROCESS_EXIT_REASON_TERMINATED,
		.flags = SYSCALL_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE,
		.status = exit_status,
	});
}

bool process_begin_exit_info(process_t *process,
		const process_exit_info_t *exit_info) {
	list_node_t completions;
	list_init(&completions);
	bool claimed = process_begin_exit_info_deferred(process, exit_info,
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
	if(process->process_charge_held) {
		if(resource_account_debit(process->resource_account,
				RESOURCE_PROCESSES, 1) != 0)
			panic("process: process charge underflow");
		process->process_charge_held = false;
	}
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
	process_wait_wake_batch_t wake_batch = {0};
	process_waiters_collect(process, &wake_batch);
	process_waiters_wake(&wake_batch);
	return 0;
}

void process_waiter_init(process_waiter_t *waiter) {
	if(!waiter) return;
	memset(waiter, 0, sizeof(*waiter));
	list_init(&waiter->node);
}

int process_waiter_attach(process_t *process, process_waiter_t *waiter,
		process_wait_wake_t wake, void *wake_context) {
	if(!process || !waiter || !wake || waiter->attached) return -EINVAL;
	irq_flags_t flags = ranked_spinlock_acquire(&process->wait_lock);
	int ret = 0;
	if(process_state_load(process) == PROCESS_DEAD) ret = 1;
	else if(process->waiter_count >= PROCESS_MAX_WAITERS) ret = -ENOSPC;
	else {
		waiter->process = process;
		waiter->wake = wake;
		waiter->wake_context = wake_context;
		waiter->attached = true;
		list_append(&process->waiters, &waiter->node);
		process->waiter_count++;
	}
	ranked_spinlock_release(&process->wait_lock, flags);
	return ret;
}

void process_waiter_detach(process_waiter_t *waiter) {
	if(!waiter) return;
	process_t *process = waiter->process;
	if(process) {
		irq_flags_t flags = ranked_spinlock_acquire(&process->wait_lock);
		if(waiter->attached && waiter->process == process) {
			list_remove(&waiter->node);
			list_init(&waiter->node);
			waiter->attached = false;
			waiter->process = NULL;
			process->waiter_count--;
		}
		ranked_spinlock_release(&process->wait_lock, flags);
	}
	while(atomic_load(&waiter->readers, ATOMIC_ACQUIRE) != 0)
		asm volatile("pause");
}

int process_exit_record_read(process_t *process,
		syscall_process_exit_record_t *out_record) {
	if(!process || !out_record) return -EINVAL;
	if(process_state_load(process) != PROCESS_DEAD) return -EAGAIN;
	*out_record = process->exit_record;
	return process->exit_record_frozen ? 0 : -EIO;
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
#if !__STDC_HOSTED__
	uintptr_t owner = (uintptr_t)per_cpu;
	uintptr_t expected = 0;
	bool outer = false;
	while(!atomic_compare_exchange_weak(&process_reaper_owner, &expected, owner,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
		if(expected == owner) break;
		expected = 0;
		asm volatile("pause");
	}
	if(expected == 0) outer = true;
#endif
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
#if !__STDC_HOSTED__
	if(outer) atomic_store(&process_reaper_owner, 0, ATOMIC_RELEASE);
#endif
}
