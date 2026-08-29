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
#include <mm/memory_object.h>

#include <kernel/sched.h>
#include <kernel/clocksource.h>
#include <kernel/integration_test.h>
#include <kernel/syscall.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/wait_operation.h>
#include <kernel/address_space_mapping.h>
#include <kernel/panic.h>
#if ZERO_PRODUCTION_ACCEPTANCE_COMPLETION && !defined(ZERO_HOST_TEST)
#include <drv/early_serial.h>
#include <kernel/apic.h>
#include <kernel/terminal_dump.h>
#endif
#if !__STDC_HOSTED__
#include <kernel/cpu.h>
#endif

#include <utils/memutils.h>

#if defined(QEMU_INTEGRATION_TEST) || defined(ZERO_HOST_TEST)
#define PROCESS_INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE \
	UINT64_C(0x534d4f4b45434844)

bool process_integration_smoke_child_debug_authorized(
		const process_t *creator, uint64_t audit_cookie) {
	return creator && creator->integration_smoke_child_factory_authorized
		&& audit_cookie == PROCESS_INTEGRATION_SMOKE_CHILD_AUDIT_COOKIE;
}
#endif

static_assert(PROCESS_ALLOCATION_SIZE <= KMALLOC_MAX_OBJECT_SIZE,
	"process allocation class is unavailable");

typedef struct process_construction_token {
	kobject_t object;
	lifetime_subscription_t owner_subscription;
	process_t *process;
} process_construction_token_t;

#ifdef ZERO_HOST_TEST
static process_waiter_test_backend_t process_waiter_test_backend;

void process_waiter_set_test_backend(
		const process_waiter_test_backend_t *backend) {
	process_waiter_test_backend = backend
		? *backend : (process_waiter_test_backend_t){0};
}
#endif

static irq_flags_t process_wait_lock(process_t *process) {
#ifdef ZERO_HOST_TEST
	if(process_waiter_test_backend.lock && process_waiter_test_backend.unlock) {
		process_waiter_test_backend.lock();
		return 0;
	}
#endif
	return ranked_spinlock_acquire(&process->wait_lock);
}

static void process_wait_unlock(process_t *process, irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	if(process_waiter_test_backend.lock && process_waiter_test_backend.unlock) {
		process_waiter_test_backend.unlock();
		return;
	}
#endif
	ranked_spinlock_release(&process->wait_lock, flags);
}
#include <utils/debug.h>
#include <utils/atomic.h>

static list_node_t process_reaper_queue GLOBAL_LIST_HEAD;
static irq_spinlock_t process_reaper_lock = {0};
#if !__STDC_HOSTED__
static volatile uintptr_t process_reaper_owner;
#endif

static void process_retire_unreferenced(process_t *process);

#if ZERO_PRODUCTION_ACCEPTANCE_COMPLETION && !defined(ZERO_HOST_TEST)
[[noreturn]] static void production_acceptance_complete(void) {
	asm volatile("cli");
	apic_fatal_stop_result_t stop = apic_fatal_stop_others();
	if(!stop.owner) while(1) asm volatile("hlt");
	early_serial_terminal_seize();
	x86_terminal_dump_begin(
		X86_TERMINAL_DUMP_COMPLETION_PRODUCTION_ACCEPTANCE);
#if ZERO_PRODUCTION_DEVICE_ACCEPTANCE
	static const char record[] =
		"personality=acceptance-completion profile=device-acceptance "
		"device_profile=q35-com2 assertion=ready authority=committed status=pass\n";
#else
	static const char record[] =
		"personality=acceptance-completion profile=generic "
		"device_profile=none assertion=ready authority=committed status=pass\n";
#endif
	x86_terminal_dump_section("zero.dump.production.v1", record,
		sizeof(record) - 1);
	x86_terminal_dump_stop(&stop);
	x86_terminal_dump_ring();
	x86_terminal_dump_end();
	while(1) asm volatile("hlt");
}
#endif

typedef struct process_wait_wake_batch {
	process_waiter_t *waiters[PROCESS_MAX_WAITERS];
	uint32_t count;
} process_wait_wake_batch_t;

static void process_exit_record_freeze_locked(process_t *process,
		const process_exit_info_t *info) {
	if(process->exit_record_frozen) {
		process->exit_record.flags |= info->flags
			& (ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE
				| ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_FAULT
				| ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_LAST_THREAD
				| ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_OWNER_TEARDOWN);
		return;
	}
	process->exit_record = (zero_experimental_wait_process_exit_record_t) {
		.record_size = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_SIZE,
		.record_version = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_RECORD_VERSION,
		.reason = info->reason,
		.flags = info->flags
			& ~(ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE
				| ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_FAULT),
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
	irq_flags_t flags = process_wait_lock(process);
	while(!list_empty(&process->waiters)) {
		if(batch->count == PROCESS_MAX_WAITERS)
			panic("process: waiter count exceeds fixed bound");
		process_waiter_t *waiter = container_of(process->waiters.next,
			process_waiter_t, node);
		list_remove(&waiter->node);
		list_init(&waiter->node);
		waiter->attached = false;
		waiter->process = NULL;
		if(waiter->operation) {
			if(!wait_operation_get(waiter->operation))
				panic("process: failed to retain waiter callback operation");
			atomic_store(&waiter->operation_callback_owned, 1, ATOMIC_RELEASE);
		} else {
			atomic_add_fetch(&waiter->readers, 1, ATOMIC_RELAXED);
		}
		process->waiter_count--;
		batch->waiters[batch->count++] = waiter;
	}
	process_wait_unlock(process, flags);
}

static void process_waiters_wake(process_wait_wake_batch_t *batch) {
	for(uint32_t i = 0; i < batch->count; i++) {
		process_waiter_t *waiter = batch->waiters[i];
		INTEGRATION_HOOK_WAIT_CALLBACK(INTEGRATION_HOOK_WAIT_PROCESS);
		if(waiter->operation) {
			wait_operation_t *operation = waiter->operation;
			wait_operation_participant_t *participant
				= waiter->operation_participant;
			(void)wait_operation_complete(operation, WAIT_RESULT_CONDITION, 0);
			(void)sched_wait_operation_wake(operation);
			waiter->operation = NULL;
			waiter->operation_participant = NULL;
			atomic_store(&waiter->operation_callback_owned, 0, ATOMIC_RELEASE);
			if(participant)
				(void)wait_operation_participant_settle(participant);
			wait_operation_put(operation);
		} else {
			waiter->wake(waiter->wake_context, WAIT_RESULT_CONDITION);
			atomic_sub_fetch(&waiter->readers, 1, ATOMIC_RELEASE);
		}
	}
}

static void process_construction_token_release(kobject_t *base) {
	process_construction_token_t *token = container_of(base,
		process_construction_token_t, object);
	if(token->process) kobject_put(&token->process->object);
	kfree(token);
}

static lifetime_death_result_t process_construction_owner_died(
		kobject_t *subscriber, void *context) {
	(void)context;
	process_construction_token_t *token = container_of(subscriber,
		process_construction_token_t, object);
	process_t *process = token->process;
	bool aborted = process_begin_exit_info(process, &(process_exit_info_t) {
		.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_CONSTRUCTION,
		.status = -ECANCELED,
	});
	if(aborted) process_retire(process);
	irq_flags_t flags = ranked_spinlock_acquire(&process->state_lock);
	bool release_owned = process->construction_token == token;
	if(release_owned) process->construction_token = NULL;
	ranked_spinlock_release(&process->state_lock, flags);
	if(release_owned) kobject_put(&token->object);
	return LIFETIME_DEATH_COMPLETE;
}

static int process_construction_bind(process_t *process, process_t *owner) {
	if(!process || !owner) return -EINVAL;
	process_construction_token_t *token = kmalloc(sizeof(*token), 0);
	if(!token) return -ENOMEM;
	memset(token, 0, sizeof(*token));
	kobject_init(&token->object, KOBJECT_TYPE_INTERNAL_PROCESS_CONSTRUCTION,
		process_construction_token_release);
	lifetime_subscription_init(&token->owner_subscription);
	if(!kobject_try_get(&process->object))
		panic("process: failed to retain construction target");
	token->process = process;
	int ret = lifetime_anchor_bind(&owner->lifetime_anchor,
		&token->owner_subscription, &token->object,
		process_construction_owner_died, token);
	if(ret == 0) process->construction_token = token;
	else kobject_put(&token->object);
	return ret;
}

bool process_construction_commit_locked(process_t *process,
		kobject_t **out_token) {
	if(!process || !out_token) return false;
	*out_token = NULL;
	process_construction_token_t *token = process->construction_token;
	if(!token) return true;
	if(!lifetime_subscription_try_commit(&token->owner_subscription))
		return false;
	process->construction_token = NULL;
	*out_token = &token->object;
	return true;
}

static void process_release(kobject_t *base) {
	process_t *process = container_of(base, process_t, object);
	if(process_state_load(process) == PROCESS_INERT
			&& atomic_load(&process->thread_count, ATOMIC_ACQUIRE) == 0) {
		(void)kobject_begin_close(&process->object);
		irq_flags_t flags = ranked_spinlock_acquire(&process->state_lock);
		process_exit_record_freeze_locked(process, &(process_exit_info_t) {
			.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_CONSTRUCTION,
			.status = -ECANCELED,
		});
		process_state_store(process, PROCESS_DYING);
		(void)lifetime_anchor_seal(&process->lifetime_anchor);
		ranked_spinlock_release(&process->state_lock, flags);
		address_space_begin_drain(&process->address_space, false);
		if(!process->lifetime_anchor.published)
			(void)lifetime_anchor_publish_death(&process->lifetime_anchor);
	}
	if(process_state_load(process) == PROCESS_DEAD) {
		kfree(process);
		return;
	}
	/* The process reaper now owns the zero-reference allocation itself. */
	process_retire_unreferenced(process);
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
	lifetime_anchor_init(&process->lifetime_anchor, &process->object);
	process_state_store(process, PROCESS_INERT);
	list_init(&process->address_space.mappings);
	list_init(&process->address_space.futex_waiters);
	list_init(&process->threads);
	list_init(&process->waiters);
	list_init(&process->exit_completion_node);
	list_init(&process->reap_node);
	capability_table_init(&process->capabilities, CAP_TABLE_DEFAULT_QUOTA);
	process->resource_account = &domain->account;
	process->audit_cookie = audit_cookie;
	process->bootstrap_debug_write_authorized
		= bootstrap_debug_write_authorized;
	process->production_init_root = false;
	process->production_acceptance_completion_armed = false;
	process->process_charge_held = true;
	capability_table_bind_resource_account(&process->capabilities,
		process->resource_account, RESOURCE_CAP_ENTRIES);
	if(address_space_identity_allocate(&process->address_space.identity) != 0) {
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
	int ret = process_create_in_domain_internal(domain, audit_cookie, true,
		out_process);
	if(ret == 0) {
		(*out_process)->production_init_root = true;
#if ZERO_PRODUCTION_ACCEPTANCE_COMPLETION
		(*out_process)->production_acceptance_completion_armed = true;
#endif
	}
	return ret;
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
			|| (rights & ~ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MASK))
		return -EINVAL;
	process_t *process;
	int ret = process_create(&process);
	if(ret != 0) return ret;
	ret = process_construction_bind(process, creator);
	if(ret == 0) ret = capability_install(&creator->capabilities, &process->object,
		rights, flags, out_handle);
	if(ret != 0) {
		if(!process_begin_exit_info(process, &(process_exit_info_t) {
			.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_CONSTRUCTION,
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

int64_t process_capability_create_syscall(process_t *creator,
		uintptr_t user_descriptor) {
	zero_experimental_construction_process_create_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed_version(user_descriptor, &descriptor,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_CREATE_DESCRIPTOR_SIZE,
		ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.reserved1 != 0
			|| descriptor.process_policy_flags != 0 || descriptor.rights == 0
			|| (descriptor.rights
				& ~ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MASK)
			|| (descriptor.capability_flags & ~CAP_ENTRY_FLAGS_MASK))
		return -EINVAL;
	if(descriptor.abi_identity
			!= ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE)
		return -ENOTSUP;
	resource_domain_t *domain = NULL;
	ret = resource_domain_lookup(creator, descriptor.resource_domain,
		ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS,
		&domain);
	if(ret != 0) return ret;
	process_t *process = NULL;
	bool debug_write_authorized = false;
#ifdef QEMU_INTEGRATION_TEST
	debug_write_authorized = process_integration_smoke_child_debug_authorized(
		creator, descriptor.audit_cookie);
#endif
	ret = process_create_in_domain_internal(domain, descriptor.audit_cookie,
		debug_write_authorized, &process);
	if(ret == 0) ret = process_construction_bind(process, creator);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0) ret = capability_install(&creator->capabilities,
		&process->object, descriptor.rights, descriptor.capability_flags,
		&handle);
	if(ret != 0 && process) {
		if(!process_begin_exit_info(process, &(process_exit_info_t) {
			.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_CONSTRUCTION,
			.status = ret,
		})) panic("process: failed to close unpublished process");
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
	kobject_t *construction_token = NULL;
	if(!process_construction_commit_locked(process, &construction_token)
			&& state == PROCESS_INERT) {
		/* Owner-death publication already owns abort; this exit joins it. */
		construction_token = NULL;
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
	bool production_acceptance_completion = process->production_init_root
		&& process->production_acceptance_completion_armed
		&& exit_info->reason
			== ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL
		&& exit_info->status == 0;
	if(production_acceptance_completion)
		process->production_acceptance_completion_armed = false;
	process->exit_completion_pending = true;
	process_state_store(process, PROCESS_DYING);
	if(!lifetime_anchor_seal(&process->lifetime_anchor))
		panic("process: live exit found sealed lifetime anchor");
	address_space_begin_drain(&process->address_space,
		state == PROCESS_ACTIVE);
	ranked_spinlock_release(&process->state_lock, irq_flags);
	if(construction_token) kobject_put(construction_token);
	list_append(completions, &process->exit_completion_node);
	if(production_acceptance_completion) {
#if ZERO_PRODUCTION_ACCEPTANCE_COMPLETION && !defined(ZERO_HOST_TEST)
		production_acceptance_complete();
#else
		panic("production acceptance completion reached unavailable backend");
#endif
	}
	if(process->production_init_root)
		panic("production init exited: status=%ld reason=%u",
			exit_info->status, exit_info->reason);
	return true;
}

bool process_begin_exit_deferred(process_t *process, int64_t exit_status,
		list_node_t *completions) {
	return process_begin_exit_info_deferred(process, &(process_exit_info_t) {
		.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED,
		.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE,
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
		(void)lifetime_anchor_publish_death(&process->lifetime_anchor);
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
		.reason = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED,
		.flags = ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_FLAG_SECONDARY_TERMINATE,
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
				!= ADDRESS_SPACE_QUIESCENT
			|| !lifetime_anchor_is_drained(&process->lifetime_anchor)) {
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
		int ret = address_space_unmap_first_quiescent(&process->address_space);
		if(ret == -ENOENT) break;
		if(ret != 0)
			panic("process: finalizer mapping detach failed ret=%d process=%p "
				"state=%u as=%u mappings_empty=%u",
				ret, (void *)process, process_state_load(process),
				address_space_state_load(&process->address_space),
					list_empty(&process->address_space.mappings));
	}

	capability_table_destroy(&process->capabilities);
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
	irq_flags_t flags = process_wait_lock(process);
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
	process_wait_unlock(process, flags);
	return ret;
}

void process_waiter_detach(process_waiter_t *waiter) {
	if(!waiter) return;
	process_t *process = waiter->process;
	if(process) {
		irq_flags_t flags = process_wait_lock(process);
		if(waiter->attached && waiter->process == process) {
			list_remove(&waiter->node);
			list_init(&waiter->node);
			waiter->attached = false;
			waiter->process = NULL;
			process->waiter_count--;
		}
		process_wait_unlock(process, flags);
	}
	while(atomic_load(&waiter->readers, ATOMIC_ACQUIRE) != 0)
		asm volatile("pause");
}

int process_waiter_attach_operation(process_t *process,
		process_waiter_t *waiter, wait_operation_t *operation,
		wait_operation_participant_t *participant,
		wait_operation_detach_t detach) {
	if(!process || !waiter || !operation || !participant || !detach
			|| waiter->attached
			|| waiter->operation)
		return -EINVAL;
	irq_flags_t flags = process_wait_lock(process);
	int ret = wait_operation_participant_attach(operation, participant, detach);
	if(ret == 0 && process_state_load(process) == PROCESS_DEAD) {
		(void)wait_operation_participant_settle(participant);
		ret = 1;
	}
	else if(ret == 0 && process->waiter_count >= PROCESS_MAX_WAITERS)
		ret = -ENOSPC;
	else if(ret == 0) {
		waiter->process = process;
		waiter->operation = operation;
		waiter->operation_participant = participant;
		waiter->attached = true;
		list_append(&process->waiters, &waiter->node);
		process->waiter_count++;
	}
	if(ret < 0 && participant->operation)
		(void)wait_operation_participant_settle(participant);
	process_wait_unlock(process, flags);
	return ret;
}

bool process_waiter_try_detach_operation(process_waiter_t *waiter) {
	if(!waiter) return true;
	if(atomic_load(&waiter->operation_callback_owned, ATOMIC_ACQUIRE) != 0)
		return false;
	if(!waiter->operation) return true;
	process_t *process = waiter->process;
	if(process) {
		irq_flags_t flags = process_wait_lock(process);
		if(waiter->attached && waiter->process == process) {
			list_remove(&waiter->node);
			list_init(&waiter->node);
			waiter->attached = false;
			waiter->process = NULL;
			process->waiter_count--;
			waiter->operation = NULL;
			waiter->operation_participant = NULL;
		}
		process_wait_unlock(process, flags);
	}
	return atomic_load(&waiter->operation_callback_owned, ATOMIC_ACQUIRE) == 0;
}

bool process_wait_is_exited(process_t *process) {
	return process && process_state_load(process) == PROCESS_DEAD;
}

int process_exit_record_read(process_t *process,
		zero_experimental_wait_process_exit_record_t *out_record) {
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
	process->reap_reference_held = true;
	list_append(&process_reaper_queue, &process->reap_node);
	irq_spinlock_release(&process_reaper_lock, irq_flags);
}

void process_retire_after_active_release(process_t *process) {
	if(!process) return;
	/* A zero-ref process is already owned by the kobject or process reaper. */
	if(!kobject_try_get(&process->object)) return;
	irq_flags_t irq_flags = irq_spinlock_acquire(&process_reaper_lock);
	if(process->reap_queued) {
		irq_spinlock_release(&process_reaper_lock, irq_flags);
		kobject_put(&process->object);
		return;
	}
	process->reap_queued = true;
	process->reap_reference_held = true;
	list_append(&process_reaper_queue, &process->reap_node);
	irq_spinlock_release(&process_reaper_lock, irq_flags);
}

static void process_retire_unreferenced(process_t *process) {
	irq_flags_t irq_flags = irq_spinlock_acquire(&process_reaper_lock);
	if(!process->reap_queued) {
		process->reap_queued = true;
		process->reap_reference_held = false;
		list_append(&process_reaper_queue, &process->reap_node);
	}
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
		bool reference_held = process->reap_reference_held;
		process->reap_queued = false;
		process->reap_reference_held = false;
		irq_spinlock_release(&process_reaper_lock, irq_flags);
		if(reference_held) kobject_put(&process->object);
		else kfree(process);
	}
#if !__STDC_HOSTED__
	if(outer) atomic_store(&process_reaper_owner, 0, ATOMIC_RELEASE);
#endif
}
