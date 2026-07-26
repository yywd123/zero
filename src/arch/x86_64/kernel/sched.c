/*
 * x86_64 调度器实现
 *
 * 职责: 全局 run queue、优先级调度、线程
 * lifecycle（create/start/block/wake/exit）、 deferred reaper。context switch
 * 通过修改返回的中断栈帧实现。
 *
 * 通用头文件 include/kernel/sched.h 定义 thread 状态和公共 API
 * 当前实现位于架构目录，因为 context switch 紧密依赖 x86 interrupt frame 布局。
 * 后续会继续分离通用调度策略与架构 context 操作
 *
 * 详见 doc/learning/scheduler.md
 */
#include <kernel/sched.h>
#include <kernel/wait_token.h>
#include <kernel/cpu.h>
#include <kernel/log.h>
#include <kernel/apic.h>
#include <kernel/paging.h>
#include <kernel/clocksource.h>
#include <kernel/deadline.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif

#include <mm/kmalloc.h>
#include <mm/buddy.h>
#include <mm/memory_object.h>
#include <mm/vmem.h>

#include <utils/debug.h>
#include <utils/lock.h>
#include <utils/memutils.h>
#include <utils/atomic.h>

static list_node_t ready_queues[PRIORITY_LEVELS];
static uint32_t ready_bitmap = 0;
static uint32_t sched_prio_active = 0;
static uint32_t sched_prio_remain = 0;
static ranked_spinlock_t sched_lock = RANKED_SPINLOCK_INITIALIZER(
	LOCK_RANK_SCHEDULER, "scheduler");
static list_node_t reaper_queue;
static irq_spinlock_t reaper_lock = {0};
static size_t reaper_queue_length;
static volatile uintptr_t reaper_owner;
#define SCHED_REMOTE_STOP_TIMEOUT TIME_1S

static struct intr_regs_frame *sched_irq_handler(struct intr_regs_frame *frame,
																								 void *data);
static void sched_enqueue_unlocked(thread_t *thread);
static void sched_remove_ready_unlocked(thread_t *thread);
static thread_t *sched_pick_next_unlocked(list_node_t *exit_completions);
static void sched_activate_prio(uint32_t prio);
static void sched_reaper_enqueue_unlocked(thread_t *thread);
static void thread_mark_exited_unlocked(thread_t *thread,
	list_node_t *exit_completions);

static void sched_finish_pending_unlocked(cpu_t volatile *cpu,
		thread_wait_cancel_t *out_wait_cancel,
		void **out_wait_cancel_context,
		thread_t **out_blocked_termination,
		list_node_t *exit_completions) {
	thread_t *previous = cpu->sched_prev_thread;
	if(previous) {
		if(previous->running_cpu != cpu->apic_id)
			panic("sched: pending thread=%p owner=%u on cpu=%u",
				(void *)previous, previous->running_cpu, cpu->apic_id);

		previous->running_cpu = THREAD_CPU_NONE;
		previous->suspend_ack_generation =
			previous->suspend_request_generation;
		bool must_terminate = previous->terminate_requested
				|| process_state_load(previous->process) >= PROCESS_DYING;
		if(must_terminate && previous->state == THREAD_BLOCKED
				&& previous->wait_lock != NULL) {
			/*
			 * wait_queue_node is protected by the condition lock, whose rank is
			 * below sched_lock.  A deferred switch-out therefore cannot retire a
			 * BLOCKED thread here: doing so leaves a DEAD thread linked in the
			 * condition queue and the next wake dereferences stale storage.
			 *
			 * Retain a temporary reference and finish cancellation after dropping
			 * sched_lock, in the mandatory condition-lock -> sched-lock order.
			 * A concurrent wake/terminate may win; the helper revalidates state and
			 * wait_lock before committing.
			 */
			previous->terminate_requested = true;
			if(!kobject_try_get(&previous->object))
				panic("sched: failed to retain blocked pending termination");
			*out_blocked_termination = previous;
		} else if(must_terminate) {
			if(previous->wait_generation != 0) {
				wait_registration_win(&previous->wait_registration,
					previous->wait_generation, WAIT_RESULT_THREAD_DEATH);
			}
			*out_wait_cancel = previous->wait_cancel;
			*out_wait_cancel_context = previous->wait_cancel_context;
			previous->wait_cancel = NULL;
			previous->wait_cancel_context = NULL;
			thread_mark_exited_unlocked(previous, exit_completions);
		}
		if(previous->state == THREAD_EXITED) {
			sched_reaper_enqueue_unlocked(previous);
		} else if(previous->state == THREAD_RUNNING
				&& previous->suspend_token_mask) {
			previous->state = THREAD_SUSPENDED;
		} else if(previous->state == THREAD_RUNNING) {
			previous->state = THREAD_READY;
			sched_enqueue_unlocked(previous);
		} else if(previous->state == THREAD_READY) {
			/* A wake raced with switch-out while ownership was retained. */
			sched_enqueue_unlocked(previous);
		}
		cpu->sched_prev_thread = NULL;
	}

	address_space_t *previous_as = cpu->sched_prev_address_space;
	address_space_t *active_as = cpu->active_address_space;
	if(previous_as && previous_as != active_as)
		address_space_release_active(previous_as);
	cpu->sched_prev_address_space = NULL;
}

static void sched_wait_cleanup_external(thread_t *thread, uint64_t generation) {
	uint32_t external = WAIT_CLEANUP_SOURCE | WAIT_CLEANUP_DEADLINE
		| WAIT_CLEANUP_DEPENDENCY;
	thread_wait_cleanup_t cleanup = thread->wait_cleanup;
	void *context = thread->wait_cleanup_context;
	uint32_t required = thread->wait_registration.cleanup_required & external;
	if(!required) return;
	if(!cleanup || wait_registration_run_cleanup(&thread->wait_registration,
			generation, external, cleanup, context) != required)
		panic("sched: failed external wait cleanup");
}

static void sched_wait_clear_registration(thread_t *thread,
		uint64_t generation) {
	irq_flags_t flags = ranked_spinlock_acquire(&sched_lock);
	if(thread->wait_generation != generation)
		panic("sched: wait generation changed during cleanup");
	thread->wait_generation = 0;
	thread->wait_token = NULL;
	thread->wait_cleanup = NULL;
	thread->wait_cleanup_context = NULL;
	ranked_spinlock_release(&sched_lock, flags);
}

static void sched_wait_await_cleanup(thread_t *thread, uint64_t generation) {
	for(;;) {
		irq_flags_t flags = ranked_spinlock_acquire(&sched_lock);
		uint64_t current = thread->wait_generation;
		ranked_spinlock_release(&sched_lock, flags);
		if(current == 0) return;
		if(current != generation)
			panic("sched: wait generation changed during cleanup hand-off");
		asm volatile("pause");
	}
}

static void sched_wait_cleanup_registration(thread_t *thread,
		uint64_t generation) {
	for(;;) {
		wait_registration_state_t state = wait_registration_state(
			&thread->wait_registration);
		if(state == WAIT_REGISTRATION_PREPARING) {
			if(!wait_registration_abort_prepare(&thread->wait_registration,
					generation))
				continue;
			if(thread->wait_cleanup)
				thread->wait_cleanup(thread->wait_cleanup_context, generation);
			wait_token_object_t *token = thread->wait_token;
			if(token) {
				while(!wait_token_object_unlink_registration(token,
						&thread->wait_registration, generation))
					asm volatile("pause");
			}
			sched_wait_clear_registration(thread, generation);
			return;
		}
		if(state == WAIT_REGISTRATION_ARMED) {
			(void)wait_registration_win(&thread->wait_registration, generation,
				WAIT_RESULT_THREAD_DEATH);
			continue;
		}
		if(wait_registration_begin_cleanup(&thread->wait_registration,
				generation)) {
			sched_wait_cleanup_external(thread, generation);
			wait_token_object_t *token = thread->wait_token;
			if(token) {
				while(!wait_token_object_unlink_registration(token,
						&thread->wait_registration, generation))
					asm volatile("pause");
				if(wait_registration_claim_cleanup(&thread->wait_registration,
						generation, WAIT_CLEANUP_TOKEN) != WAIT_CLEANUP_TOKEN
						|| !wait_registration_complete_cleanup(
							&thread->wait_registration, generation,
							WAIT_CLEANUP_TOKEN))
					panic("sched: failed token wait cleanup");
			}
			if(wait_registration_claim_cleanup(&thread->wait_registration,
					generation, WAIT_CLEANUP_SCHEDULER)
						!= WAIT_CLEANUP_SCHEDULER
					|| !wait_registration_complete_cleanup(
						&thread->wait_registration, generation,
						WAIT_CLEANUP_SCHEDULER)
					|| !wait_registration_consume(&thread->wait_registration,
						generation))
				panic("sched: failed scheduler wait cleanup");
			sched_wait_clear_registration(thread, generation);
			return;
		}
		state = wait_registration_state(&thread->wait_registration);
		if(state == WAIT_REGISTRATION_CLEANING
				|| state == WAIT_REGISTRATION_CONSUMED) {
			sched_wait_await_cleanup(thread, generation);
			return;
		}
		panic("sched: invalid wait cleanup state=%u", state);
	}
}

static void sched_finish_blocked_termination(thread_t *thread) {
	if(!thread) return;

	list_node_t exit_completions;
	list_init(&exit_completions);
	thread_wait_cancel_t wait_cancel = NULL;
	void *wait_cancel_context = NULL;
	ranked_spinlock_t *wait_lock = NULL;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(thread->state == THREAD_BLOCKED && thread->terminate_requested)
		wait_lock = thread->wait_lock;
	ranked_spinlock_release(&sched_lock, irq_flags);

	if(wait_lock) {
		irq_flags_t wait_irq_flags = ranked_spinlock_acquire(wait_lock);
		irq_flags = ranked_spinlock_acquire(&sched_lock);
		if(thread->state == THREAD_BLOCKED && thread->wait_lock == wait_lock
				&& thread->terminate_requested) {
			list_remove(&thread->wait_queue_node);
			thread->wait_lock = NULL;
			wait_cancel = thread->wait_cancel;
			wait_cancel_context = thread->wait_cancel_context;
			thread->wait_cancel = NULL;
			thread->wait_cancel_context = NULL;
			thread_mark_exited_unlocked(thread, &exit_completions);
			sched_reaper_enqueue_unlocked(thread);
		}
		ranked_spinlock_release(&sched_lock, irq_flags);
		ranked_spinlock_release(wait_lock, wait_irq_flags);
	}

	process_complete_exit_deferred(&exit_completions);
	if(wait_cancel) wait_cancel(wait_cancel_context);
	kobject_put(&thread->object);
}

static void sched_transition(cpu_t volatile *cpu, uint32_t from, uint32_t to) {
	uint32_t expected = from;
	if(!atomic_compare_exchange_strong(&cpu->sched_transition_stage, &expected, to,
			ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		panic("sched: invalid transition cpu=%u expected=%u actual=%u next=%u",
			cpu->apic_id, from, expected, to);
}

static void sched_validate_commit(cpu_t volatile *cpu,
		struct intr_regs_frame *frame) {
	thread_t *next = cpu->sched_next_thread;
	address_space_t *next_as = cpu->sched_next_address_space;
	if(!next) {
		if(next_as || frame->cr3 != g_kernel_pgd_paddr)
			panic("sched: invalid idle commit cpu=%u as=%p cr3=%lx kernel=%lx",
				cpu->apic_id, (void *)next_as, frame->cr3, g_kernel_pgd_paddr);
		return;
	}
	if(!next_as || next_as != &next->process->address_space
			|| next->state != THREAD_RUNNING
			|| next->running_cpu != cpu->apic_id
			|| frame != next->saved_context
			|| frame->cr3 != vmem_strip_mask((uintptr_t)next_as->pgd))
		panic("sched: invalid thread commit cpu=%u next=%p as=%p state=%u "
			"owner=%u frame=%p saved=%p cr3=%lx",
			cpu->apic_id, (void *)next, (void *)next_as, next->state,
			next->running_cpu, (void *)frame, (void *)next->saved_context,
			frame->cr3);
}

static void thread_account_exit_unlocked(thread_t *thread,
		list_node_t *exit_completions) {
	if(thread->exit_accounted) return;
	thread->exit_accounted = true;
	uint32_t remaining =
			atomic_sub_fetch(&thread->process->live_thread_count, 1, ATOMIC_ACQ_REL);
	if(remaining == 0
			&& process_begin_exit_info_deferred(thread->process,
				&(process_exit_info_t) {
					.reason = SYSCALL_PROCESS_EXIT_REASON_LAST_THREAD,
					.flags = SYSCALL_PROCESS_EXIT_FLAG_LAST_THREAD,
					.status = thread->process->exit_status,
					.winning_thread_identity = thread->object.debug_id,
				}, exit_completions)) {
		/*
		 * live_thread_count 归零时不会再有 BLOCKED/RUNNING thread，
		 * 但 process 仍可能含有从未 start 的 INERT thread。
		 */
		irq_flags_t process_irq_flags = ranked_spinlock_acquire(
			&thread->process->state_lock);
		thread_t *owned = NULL;
		list_for_each_entry(owned, &thread->process->threads, process_node) {
			if(owned->state != THREAD_INERT) continue;
			if(owned->scheduler_ref_held)
				panic("sched: failed to retain inert thread for reaper");
			/*
			 * 最后 capability 已关闭的 INERT thread 可能已经是零引用，
			 * 但尚未由 kobject reaper 从 process 链表脱离。它的 release
			 * path 负责减少 thread_count，不能把这个合法窗口当作引用丢失。
			 */
			if(!kobject_try_get(&owned->object)) continue;
			owned->scheduler_ref_held = true;
			owned->terminate_requested = true;
			owned->exit_accounted = true;
			if(kobject_begin_close(&owned->object) != 0)
				panic("sched: failed to close inert process thread");
			owned->state = THREAD_EXITED;
			sched_reaper_enqueue_unlocked(owned);
		}
		ranked_spinlock_release(&thread->process->state_lock,
			process_irq_flags);
	}
}

static void thread_mark_exited_unlocked(thread_t *thread,
		list_node_t *exit_completions) {
	if(thread->state == THREAD_EXITED || thread->state == THREAD_DEAD) return;
	if(thread->state == THREAD_INERT) {
		if(thread->scheduler_ref_held || !kobject_try_get(&thread->object))
			panic("sched: failed to retain inert thread for reaper");
		thread->scheduler_ref_held = true;
	}
	if(kobject_begin_close(&thread->object) != 0)
		panic("sched: live thread state without live kobject lifecycle");
	thread->state = THREAD_EXITED;
	thread_account_exit_unlocked(thread, exit_completions);
}

static void thread_release(kobject_t *base) {
	thread_t *thread = container_of(base, thread_t, object);
	if(thread->state == THREAD_INERT) {
		process_t *process = thread->process;
		/* Settle the charge before thread_count can make the process finalizable. */
		if(thread->resource_charge_held) {
			if(resource_account_debit(process->resource_account,
					RESOURCE_THREADS, 1) != 0)
				panic("sched: inert thread resource charge underflow");
			thread->resource_charge_held = false;
		}
		irq_flags_t irq_flags = ranked_spinlock_acquire(&process->state_lock);
		list_remove(&thread->process_node);
		uint32_t remaining = atomic_sub_fetch(
			&process->thread_count, 1, ATOMIC_ACQ_REL);
		bool retire_process = remaining == 0
			&& process_state_load(process) == PROCESS_DYING;
		ranked_spinlock_release(&process->state_lock, irq_flags);
		if(retire_process) process_retire(process);
		paging_guarded_stack_release(&thread->kernel_stack);
		thread->state = THREAD_DEAD;
		atomic_store(&thread->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
		kobject_put(&process->object);
	}
	if(thread->state != THREAD_DEAD)
		panic("sched: releasing non-dead thread state=%u", thread->state);
	if(thread->resource_charge_held)
		panic("sched: releasing thread with resource charge");
	kfree(thread);
}

static int
thread_start_context_validate(process_t *process,
															const thread_start_context_t *context) {
	if(!process || !context) return -EINVAL;
	if(!process->address_space.pgd) return -EFAULT;
	process_state_t state = process_state_load(process);
	if(state != PROCESS_INERT && state != PROCESS_ACTIVE)
		return -EPERM;

	uintptr_t entry = context->instruction_pointer;
	uintptr_t stack_pointer = context->stack_pointer;
	uintptr_t stack_base = context->stack_base;
	size_t stack_size = context->stack_size;
	uintptr_t fs_base = context->fs_base;
	if(entry == 0 || stack_pointer == 0 || stack_size == 0
		 || (stack_base & MEM_4KMASK) || (stack_size & MEM_4KMASK))
		return -EINVAL;
	if(stack_size > UINTPTR_MAX - stack_base) return -EOVERFLOW;
	if(fs_base != 0 && (!paging_vaddr_canonical(fs_base)
			|| fs_base >= USER_CANONICAL_TOP))
		return -EFAULT;
	if(!user_vaddr_range_allowed(entry, 1)
		 || !user_vaddr_range_allowed(stack_base, stack_size))
		return -EFAULT;
	if(stack_pointer <= stack_base || stack_pointer > stack_base + stack_size
			 || (stack_pointer & 0xf))
		return -EINVAL;
	if(context->fs_base != 0
			&& !user_vaddr_range_allowed(context->fs_base, 1))
		return -EFAULT;
	if(!address_space_user_access_ok_under_active_ref(
				 &process->address_space, entry, USER_ACCESS_EXECUTE)
		 || !address_space_user_stack_range_ok_under_active_ref(
				 &process->address_space, stack_base, stack_size))
		return -EFAULT;
	return 0;
}

void sched_init(void) {
	for(int i = 0; i < PRIORITY_LEVELS; i++) { list_init(&ready_queues[i]); }
	list_init(&reaper_queue);
	reaper_queue_length = 0;
	deadline_init();

	sched_activate_prio(PRIORITY_HIGH);

	if(intr_register_handler(INTERRUPT_VECTOR_APIC_TIMER,
													 sched_irq_handler,
													 (void *)(uintptr_t)SCHED_ENTRY_TIMER)
				 != 0
		 || intr_register_handler(INTERRUPT_VECTOR_SCHED_YIELD,
															sched_irq_handler,
															(void *)(uintptr_t)SCHED_ENTRY_YIELD)
						!= 0
		 || intr_register_handler(INTERRUPT_VECTOR_SCHED_RESCHEDULE,
															sched_irq_handler,
															(void *)(uintptr_t)SCHED_ENTRY_RESCHEDULE)
						!= 0)
		panic("sched: failed to register scheduler interrupt vectors");
}

void sched_init_cpu(void) {
	per_cpu->current_thread = NULL;
	per_cpu->sched_next_thread = NULL;
	per_cpu->sched_next_address_space = NULL;
	per_cpu->active_address_space = NULL;
	per_cpu->sched_prev_address_space = NULL;
	per_cpu->sched_prev_thread = NULL;
	per_cpu->sched_idle_frame = NULL;
	per_cpu->user_fs_base = 0;
	atomic_store(&per_cpu->sched_transition_stage,
		CPU_SCHED_OUTSIDE, ATOMIC_RELAXED);
	atomic_store(&per_cpu->active_pgd_paddr, g_kernel_pgd_paddr, ATOMIC_RELEASE);
	atomic_store(&per_cpu->address_space_state, CPU_AS_KERNEL, ATOMIC_RELEASE);
	atomic_fetch_or(&per_cpu->flags, CPU_STARTED, ATOMIC_RELEASE);
}

static int thread_create_internal(process_t *process,
		const thread_start_context_t *start_context,
		capability_table_t *install_table, uint64_t rights, uint32_t flags,
		cap_handle_t *out_handle, thread_t **out_thread) {
	if(!out_thread) return -EINVAL;
	*out_thread = NULL;
	if(out_handle) *out_handle = CAP_HANDLE_INVALID;

	if(!process) return -EINVAL;
	bool address_space_ref_held = false;
	bool resource_charge_held = false;
	bool process_ref_held = false;
	bool kernel_stack_held = false;
	thread_t *thread = NULL;
	resource_account_t *account = process->resource_account;
	irq_flags_t state_irq_flags = ranked_spinlock_acquire(&process->state_lock);
	process_state_t process_state = process_state_load(process);
	bool reserved = (process_state == PROCESS_INERT
			|| process_state == PROCESS_ACTIVE)
		&& address_space_try_reserve_operation(&process->address_space);
	ranked_spinlock_release(&process->state_lock, state_irq_flags);
	if(!reserved) return -EPERM;
	address_space_ref_held = true;

	int ret = thread_start_context_validate(process, start_context);
	if(ret != 0) goto unwind;
	ret = resource_account_charge(account, RESOURCE_THREADS, 1);
	if(ret != 0) goto unwind;
	resource_charge_held = true;

	thread = kmalloc(sizeof(thread_t), 0);
	if(!thread) {
		ret = -ENOMEM;
		goto unwind;
	}

	memset(thread, 0, sizeof(thread_t));
	kobject_init(&thread->object, KOBJECT_TYPE_THREAD, thread_release);
	thread->state = THREAD_DEAD;
	thread->resource_charge_held = true;
	list_init(&thread->run_queue_node);
	list_init(&thread->wait_queue_node);
	list_init(&thread->reap_queue_node);
	list_init(&thread->process_node);
	wait_registration_init(&thread->wait_registration);

	if(!kobject_try_get(&process->object)) {
		ret = -EPIPE;
		goto unwind;
	}
	process_ref_held = true;
	thread->running_cpu = THREAD_CPU_NONE;
	thread->retire_cpu = THREAD_CPU_NONE;
	thread->priority = PRIORITY_DEFAULT;
	thread->process = process;

#ifdef QEMU_INTEGRATION_TEST
	if(qemu_test_thread_create_fault(TEST_THREAD_CREATE_FAULT_KERNEL_STACK,
			process)) {
		ret = -ENOMEM;
		goto unwind;
	}
#endif
	ret = paging_thread_kernel_stack_alloc(&thread->kernel_stack);
	if(ret < 0) {
		ret = -ENOMEM;
		goto unwind;
	}
	kernel_stack_held = true;
	thread->stack_bottom = thread->kernel_stack.usable_bottom;
	thread->stack_top = thread->kernel_stack.usable_top;
	thread->user_stack_base = start_context->stack_base;
	thread->user_stack_size = start_context->stack_size;
	thread->user_fs_base = start_context->fs_base;

	struct intr_regs_frame *frame =
			(struct intr_regs_frame *)(thread->stack_top - 16
															 - sizeof(struct intr_regs_frame));
	memset(frame, 0, sizeof(*frame));
	frame->fx_state = (uint8_t *)frame - FXSAVE_AREA_SIZE;
	memset(frame->fx_state, 0, FXSAVE_AREA_SIZE);
	*(uint16_t *)&frame->fx_state[FXSAVE_FCW_OFFSET] = FXSAVE_FCW_INITIAL_VALUE;
	*(uint32_t *)&frame->fx_state[FXSAVE_MXCSR_OFFSET] = MXCSR_INITIAL_VALUE;
	frame->cr3 = vmem_strip_mask((uintptr_t)process->address_space.pgd);
	frame->rsp = start_context->stack_pointer;
	frame->rip = start_context->instruction_pointer;
	frame->regs.rdi = start_context->initial_argument0;
	frame->regs.rsi = start_context->initial_argument1;
	frame->cs = GDT_USER_CS_SELECTOR;
	frame->ss = GDT_USER_DS_SELECTOR;
	frame->rflags = INITIAL_THREAD_RFLAGS;
	thread->saved_context = frame;

#ifdef QEMU_INTEGRATION_TEST
	(void)qemu_test_thread_create_fault(TEST_THREAD_CREATE_FAULT_PROCESS_DYING,
		process);
#endif
	irq_flags_t irq_flags = ranked_spinlock_acquire(&process->state_lock);
	process_state_t state = process_state_load(process);
	if(state != PROCESS_INERT && state != PROCESS_ACTIVE) {
		ret = -EPERM;
		goto unlock_unwind;
	}
	if(install_table) {
		ret = capability_install(install_table, &thread->object, rights, flags,
			out_handle);
		if(ret != 0) goto unlock_unwind;
	}
	thread->state = THREAD_INERT;
	list_append(&process->threads, &thread->process_node);
	atomic_add_fetch(&process->thread_count, 1, ATOMIC_RELAXED);
	ranked_spinlock_release(&process->state_lock, irq_flags);
	address_space_release_active(&process->address_space);
	address_space_ref_held = false;

	*out_thread = thread;
	return 0;

unlock_unwind:
	ranked_spinlock_release(&process->state_lock, irq_flags);
unwind:
	if(kernel_stack_held)
		paging_guarded_stack_release(&thread->kernel_stack);
	if(process_ref_held) kobject_put(&process->object);
	if(resource_charge_held) {
		if(resource_account_debit(account, RESOURCE_THREADS, 1) != 0)
			panic("sched: thread create resource charge underflow");
		if(thread) thread->resource_charge_held = false;
	}
	if(address_space_ref_held)
		address_space_release_active(&process->address_space);
	if(thread) kobject_put(&thread->object);
	return ret;
}

int thread_create(process_t *process,
		const thread_start_context_t *start_context, thread_t **out_thread) {
	return thread_create_internal(process, start_context, NULL, 0, 0, NULL,
		out_thread);
}

int thread_start(thread_t *thread) {
	if(!thread) return -EINVAL;

	irq_flags_t sched_irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(thread->state != THREAD_INERT || thread->running_cpu != THREAD_CPU_NONE
		 || !list_empty(&thread->run_queue_node)) {
		ranked_spinlock_release(&sched_lock, sched_irq_flags);
		return -EPERM;
	}

	irq_flags_t process_irq_flags = ranked_spinlock_acquire(&thread->process->state_lock);
	process_state_t process_state = process_state_load(thread->process);
	if(process_state != PROCESS_INERT && process_state != PROCESS_ACTIVE) {
		ranked_spinlock_release(&thread->process->state_lock, process_irq_flags);
		ranked_spinlock_release(&sched_lock, sched_irq_flags);
		return -EPERM;
	}
	address_space_t *address_space = &thread->process->address_space;
	if(!address_space_try_reserve_operation(address_space)) {
		ranked_spinlock_release(&thread->process->state_lock, process_irq_flags);
		ranked_spinlock_release(&sched_lock, sched_irq_flags);
		return -EPIPE;
	}
	irq_flags_t page_irq_flags = ranked_spinlock_acquire(
		&address_space->page_table_lock);
	bool context_valid = paging_user_is_accessible(address_space->pgd,
		thread->saved_context->rip, USER_ACCESS_EXECUTE)
		&& paging_user_stack_check_range(address_space->pgd,
			thread->user_stack_base, thread->user_stack_size)
		&& (thread->user_fs_base == 0
			|| (paging_vaddr_canonical(thread->user_fs_base)
				&& thread->user_fs_base < USER_CANONICAL_TOP));
	if(!context_valid) {
		ranked_spinlock_release(&address_space->page_table_lock, page_irq_flags);
		ranked_spinlock_release(&thread->process->state_lock, process_irq_flags);
		ranked_spinlock_release(&sched_lock, sched_irq_flags);
		address_space_release_active(address_space);
		return -EFAULT;
	}
	if(thread->scheduler_ref_held || !kobject_try_get(&thread->object)) {
		ranked_spinlock_release(&address_space->page_table_lock, page_irq_flags);
		ranked_spinlock_release(&thread->process->state_lock, process_irq_flags);
		ranked_spinlock_release(&sched_lock, sched_irq_flags);
		address_space_release_active(address_space);
		panic("sched: failed to acquire scheduler thread reference");
	}
	thread->scheduler_ref_held = true;
	atomic_add_fetch(&thread->process->live_thread_count, 1, ATOMIC_RELAXED);
	if(process_state == PROCESS_INERT)
		process_state_store(thread->process, PROCESS_ACTIVE);

	if(thread->suspend_token_mask) {
		thread->state = THREAD_SUSPENDED;
	} else {
		thread->state = THREAD_READY;
		sched_enqueue_unlocked(thread);
	}
	ranked_spinlock_release(&address_space->page_table_lock, page_irq_flags);
	ranked_spinlock_release(&thread->process->state_lock, process_irq_flags);
	ranked_spinlock_release(&sched_lock, sched_irq_flags);
	address_space_release_active(address_space);
	apic_ipi_broadcast_excluding_self(INTERRUPT_VECTOR_SCHED_RESCHEDULE);

	return 0;
}

static thread_suspend_token_t thread_suspend_token_make(uint32_t slot,
																												uint32_t generation) {
	return ((uint64_t)generation << 32) | (slot + 1);
}

int thread_suspend(thread_t *thread, thread_suspend_token_t *out_token) {
	if(!thread || !out_token) return -EINVAL;
	*out_token = 0;
	if(thread == per_cpu->current_thread) return -EDEADLK;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(thread->state == THREAD_EXITED || thread->state == THREAD_DEAD) {
		ranked_spinlock_release(&sched_lock, irq_flags);
		return -EPIPE;
	}

	uint32_t slot;
	uint32_t generation = 0;
	for(slot = 0; slot < THREAD_SUSPEND_TOKEN_SLOTS; slot++) {
		if((thread->suspend_token_mask & BIT(slot))
				|| (thread->suspend_generation_exhausted_mask & BIT(slot)))
			continue;
		if(thread->suspend_generations[slot]
				>= THREAD_SUSPEND_GENERATION_MAX) {
			thread->suspend_generation_exhausted_mask |= BIT(slot);
			continue;
		}
		generation = ++thread->suspend_generations[slot];
		break;
	}

	if(slot == THREAD_SUSPEND_TOKEN_SLOTS) {
		ranked_spinlock_release(&sched_lock, irq_flags);
		return -ENOSPC;
	}

	thread->suspend_token_mask |= BIT(slot);
	*out_token = thread_suspend_token_make(slot, generation);

	if(thread->state == THREAD_READY) {
		sched_remove_ready_unlocked(thread);
		thread->state = THREAD_SUSPENDED;
	}

	bool running = thread->state == THREAD_RUNNING;
	bool remote_running = running && thread != per_cpu->current_thread;
	uint32_t request_generation = 0;
	uint32_t target_cpu = THREAD_CPU_NONE;
	if(remote_running) {
		target_cpu = thread->running_cpu;
		request_generation = ++thread->suspend_request_generation;
		if(request_generation == 0)
			request_generation = ++thread->suspend_request_generation;
	}
	ranked_spinlock_release(&sched_lock, irq_flags);

	if(remote_running) {
		apic_ipi_send(target_cpu, IPI_FIXED,
			INTERRUPT_VECTOR_SCHED_RESCHEDULE);
	} else if(running) {
		sched_reschedule_all();
	}
	uint64_t deadline = clocksource_ns() + SCHED_REMOTE_STOP_TIMEOUT;
	while(remote_running) {
		irq_flags = ranked_spinlock_acquire(&sched_lock);
		bool stopped = thread->state != THREAD_RUNNING
			&& thread->running_cpu == THREAD_CPU_NONE
			&& thread->suspend_ack_generation >= request_generation;
		bool timed_out = clocksource_ns() >= deadline;
		thread_state_t timeout_state = thread->state;
		uint32_t timeout_owner = thread->running_cpu;
		if(timed_out && !stopped
				&& (thread->suspend_token_mask & BIT(slot))
				&& thread->suspend_generations[slot] == generation)
			thread->suspend_token_mask &= ~BIT(slot);
		ranked_spinlock_release(&sched_lock, irq_flags);
		if(stopped) break;
		if(timed_out) {
			*out_token = 0;
			printk("sched: remote suspend timeout thread=%p target=%u "
				"request=%u state=%u owner=%u\n",
				(void *)thread, target_cpu, request_generation,
				timeout_state, timeout_owner);
			return -ETIMEDOUT;
		}
		asm volatile("pause");
	}

	return 0;
}

int thread_resume(thread_t *thread, thread_suspend_token_t token) {
	if(!thread || token == 0) return -EINVAL;

	uint32_t encoded_slot = (uint32_t)token;
	uint32_t generation = (uint32_t)(token >> 32);
	if(encoded_slot == 0 || encoded_slot > THREAD_SUSPEND_TOKEN_SLOTS
			 || generation == 0 || generation > THREAD_SUSPEND_GENERATION_MAX)
		return -EINVAL;

	uint32_t slot = encoded_slot - 1;
	bool enqueued = false;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(!(thread->suspend_token_mask & BIT(slot))
		 || thread->suspend_generations[slot] != generation) {
		ranked_spinlock_release(&sched_lock, irq_flags);
		return -ESTALE;
	}

	thread->suspend_token_mask &= ~BIT(slot);

	if(thread->suspend_token_mask == 0 && thread->state == THREAD_SUSPENDED) {
		thread->state = THREAD_READY;
		if(thread->running_cpu == THREAD_CPU_NONE) {
			sched_enqueue_unlocked(thread);
			enqueued = true;
		}
	}
	ranked_spinlock_release(&sched_lock, irq_flags);

	if(enqueued) sched_reschedule_all();

	return 0;
}

#if defined(QEMU_INTEGRATION_TEST) \
		&& (QEMU_TEST_INJECT_MASK & TEST_INJECT_SCHED_BLOCKED_CANCEL)
static void sched_test_wait_for_blocked_owner_release(thread_t *thread,
		ranked_spinlock_t *wait_lock) {
	/* Make the historical deferred switch-out ordering deterministic in QEMU. */
	if(!wait_lock) return;
	integration_test_inject(TEST_INJECT_SCHED_BLOCKED_CANCEL);
	uint64_t deadline = clocksource_ns() + SCHED_REMOTE_STOP_TIMEOUT;
	while(1) {
		irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
		bool owner_released = thread->running_cpu == THREAD_CPU_NONE;
		ranked_spinlock_release(&sched_lock, irq_flags);
		if(owner_released) return;
		if(clocksource_ns() >= deadline)
			panic("test: blocked cancel owner did not release thread=%p cpu=%u",
				(void *)thread, thread->running_cpu);
		asm volatile("pause");
	}
}
#endif

int thread_terminate(thread_t *thread) {
	if(!thread) return -EINVAL;

	list_node_t exit_completions;
	list_init(&exit_completions);
	bool reschedule = false;
	uint64_t formal_wait_generation = 0;
	ranked_spinlock_t *wait_lock = NULL;
	thread_wait_cancel_t wait_cancel = NULL;
	void *wait_cancel_context = NULL;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(thread->state == THREAD_EXITED || thread->state == THREAD_DEAD) {
		ranked_spinlock_release(&sched_lock, irq_flags);
		return -EPIPE;
	}
	if(thread->state == THREAD_INERT) {
		if(thread->scheduler_ref_held || !kobject_try_get(&thread->object)) {
			ranked_spinlock_release(&sched_lock, irq_flags);
			panic("sched: failed to retain terminated inert thread");
		}
		thread->scheduler_ref_held = true;
		thread->terminate_requested = true;
		thread->exit_accounted = true;
		if(kobject_begin_close(&thread->object) != 0)
			panic("sched: failed to close terminated inert thread");
		thread->state = THREAD_EXITED;
		sched_reaper_enqueue_unlocked(thread);
		ranked_spinlock_release(&sched_lock, irq_flags);
		return 0;
	}

	thread->terminate_requested = true;
	if(thread->state == THREAD_READY) {
		sched_remove_ready_unlocked(thread);
		if(thread->wait_generation != 0) {
			formal_wait_generation = thread->wait_generation;
			wait_registration_win(&thread->wait_registration,
				formal_wait_generation, WAIT_RESULT_THREAD_DEATH);
		}
		wait_cancel = thread->wait_cancel;
		wait_cancel_context = thread->wait_cancel_context;
		thread->wait_cancel = NULL;
		thread->wait_cancel_context = NULL;
		thread_mark_exited_unlocked(thread, &exit_completions);
		sched_reaper_enqueue_unlocked(thread);
	} else if(thread->state == THREAD_SUSPENDED) {
		if(thread->wait_generation != 0) {
			formal_wait_generation = thread->wait_generation;
			wait_registration_win(&thread->wait_registration,
				formal_wait_generation, WAIT_RESULT_THREAD_DEATH);
		}
		wait_cancel = thread->wait_cancel;
		wait_cancel_context = thread->wait_cancel_context;
		thread->wait_cancel = NULL;
		thread->wait_cancel_context = NULL;
		thread_mark_exited_unlocked(thread, &exit_completions);
		sched_reaper_enqueue_unlocked(thread);
	} else if(thread->state == THREAD_RUNNING) {
		reschedule = true;
	} else if(thread->state == THREAD_BLOCKED) {
		wait_lock = thread->wait_lock;
		if(!wait_lock) {
			formal_wait_generation = thread->wait_generation;
			wait_registration_win(&thread->wait_registration,
				formal_wait_generation, WAIT_RESULT_THREAD_DEATH);
		}
		reschedule = thread->running_cpu != THREAD_CPU_NONE;
	}
	ranked_spinlock_release(&sched_lock, irq_flags);
	process_complete_exit_deferred(&exit_completions);
	if(reschedule) sched_reschedule_all();
	if(formal_wait_generation != 0)
		(void)sched_wait_wake(thread, formal_wait_generation);

#if defined(QEMU_INTEGRATION_TEST) \
		&& (QEMU_TEST_INJECT_MASK & TEST_INJECT_SCHED_BLOCKED_CANCEL)
	sched_test_wait_for_blocked_owner_release(thread, wait_lock);
#endif

	/* 按 condition lock -> sched_lock 的固定顺序取消阻塞登记。 */
	if(wait_lock) {
		irq_flags_t wait_irq_flags = ranked_spinlock_acquire(wait_lock);
		irq_flags = ranked_spinlock_acquire(&sched_lock);
		if(thread->state == THREAD_BLOCKED && thread->wait_lock == wait_lock) {
			list_remove(&thread->wait_queue_node);
			thread->wait_lock = NULL;
			wait_cancel = thread->wait_cancel;
			wait_cancel_context = thread->wait_cancel_context;
			thread->wait_cancel = NULL;
			thread->wait_cancel_context = NULL;
			thread_mark_exited_unlocked(thread, &exit_completions);
			sched_reaper_enqueue_unlocked(thread);
		}
		ranked_spinlock_release(&sched_lock, irq_flags);
		ranked_spinlock_release(wait_lock, wait_irq_flags);
		process_complete_exit_deferred(&exit_completions);
		if(wait_cancel) wait_cancel(wait_cancel_context);
	} else if(wait_cancel) {
		wait_cancel(wait_cancel_context);
	}

	return 0;
}

void sched_terminate_process_threads(process_t *process) {
	if(!process) return;

	while(1) {
		thread_t *target = NULL;
		irq_flags_t sched_irq_flags = ranked_spinlock_acquire(&sched_lock);
		irq_flags_t process_irq_flags = ranked_spinlock_acquire(
			&process->state_lock);
		thread_t *thread = NULL;
		list_for_each_entry(thread, &process->threads, process_node) {
			if(thread->terminate_requested || thread->state == THREAD_EXITED
					|| thread->state == THREAD_DEAD)
				continue;
			/* 零引用 INERT thread 已由 kobject reaper 接管，等待其脱链。 */
			if(!kobject_try_get(&thread->object)) continue;
			target = thread;
			break;
		}
		ranked_spinlock_release(&process->state_lock, process_irq_flags);
		ranked_spinlock_release(&sched_lock, sched_irq_flags);

		if(!target) break;
		int ret = thread_terminate(target);
		kobject_put(&target->object);
		if(ret != 0 && ret != -EPIPE)
			panic("sched: failed to terminate process thread ret=%d", ret);
	}
}

thread_state_t thread_state_load(thread_t *thread) {
	if(!thread) return THREAD_DEAD;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	thread_state_t state = thread->state;
	ranked_spinlock_release(&sched_lock, irq_flags);
	return state;
}

void sched_reschedule_all(void) {
	bool has_remote_cpu = false;
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		if(cpu->apic_id != per_cpu->apic_id
				&& (atomic_load(&cpu->flags, ATOMIC_ACQUIRE) & CPU_STARTED)) {
			has_remote_cpu = true;
			break;
		}
	}
	if(has_remote_cpu) {
		apic_ipi_broadcast_excluding_self(INTERRUPT_VECTOR_SCHED_RESCHEDULE);
	} else {
		apic_ipi_send(per_cpu->apic_id, IPI_FIXED,
			INTERRUPT_VECTOR_SCHED_RESCHEDULE);
	}
}

int thread_capability_lookup(process_t *caller,
														 cap_handle_t handle,
														 uint64_t rights,
														 thread_t **out_thread) {
	if(!caller || !out_thread) return -EINVAL;
	*out_thread = NULL;

	kobject_t *base;
	int ret = capability_lookup(
			&caller->capabilities, handle, KOBJECT_TYPE_THREAD, rights, &base);
	if(ret != 0) return ret;

	*out_thread = container_of(base, thread_t, object);

	return 0;
}

int thread_capability_lookup_inspect(process_t *caller,
	cap_handle_t handle, uint64_t rights, thread_t **out_thread) {
	if(!caller || !out_thread) return -EINVAL;
	*out_thread = NULL;

	kobject_t *base;
	int ret = capability_lookup_inspect(&caller->capabilities, handle,
		KOBJECT_TYPE_THREAD, rights, &base);
	if(ret != 0) return ret;

	*out_thread = container_of(base, thread_t, object);
	return 0;
}

int thread_capability_create(process_t *caller,
														 cap_handle_t process_handle,
														 const thread_start_context_t *start_context,
														 uint64_t rights,
														 uint32_t flags,
														 cap_handle_t *out_handle) {
	if(!caller || !out_handle || rights == 0 || (rights & ~CAP_RIGHT_THREAD_ALL))
		return -EINVAL;

	process_t *process;
	int ret = process_capability_lookup(
			caller, process_handle, CAP_RIGHT_PROCESS_CREATE_THREAD, &process);
	if(ret != 0) return ret;

	thread_t *thread;
	ret = thread_create_internal(process, start_context, &caller->capabilities,
		rights, flags, out_handle, &thread);
	kobject_put(&process->object);
	if(ret != 0) return ret;

	kobject_put(&thread->object);
	return 0;
}

void sched_yield(void) {
	asm volatile("int %0" : : "i"(INTERRUPT_VECTOR_SCHED_YIELD));
}

static void sched_enqueue_unlocked(thread_t *thread) {
	if(thread->state != THREAD_READY || thread->running_cpu != THREAD_CPU_NONE
		 || !list_empty(&thread->run_queue_node)) {
		panic("sched: invalid enqueue thread=%p state=%u owner=%u node_linked=%u",
					(void *)thread,
					thread->state,
					thread->running_cpu,
					!list_empty(&thread->run_queue_node));
	}

	uint32_t prio = thread->priority;
	if(prio >= PRIORITY_LEVELS) prio = PRIORITY_LEVELS - 1;

	list_append(&ready_queues[prio], &thread->run_queue_node);
	ready_bitmap |= BIT(prio);
}

static void sched_remove_ready_unlocked(thread_t *thread) {
	if(thread->state != THREAD_READY || list_empty(&thread->run_queue_node))
		panic("sched: removing thread not present in ready queue");

	uint32_t prio = thread->priority;
	if(prio >= PRIORITY_LEVELS) prio = PRIORITY_LEVELS - 1;

	list_remove(&thread->run_queue_node);

	if(list_empty(&ready_queues[prio])) ready_bitmap &= ~BIT(prio);
}

static void sched_activate_prio(uint32_t prio) {
	sched_prio_active = prio;
	sched_prio_remain = PRIORITY_LEVELS - prio;
}

void sched_block_current_on_locked(list_node_t *wait_list,
		ranked_spinlock_t *wait_lock, thread_wait_cancel_t cancel,
		void *cancel_context) {
	if(!wait_list || !wait_lock) panic("sched: invalid wait registration");
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	thread_t *current = per_cpu->current_thread;
	if(!current || current->state != THREAD_RUNNING
		 || current->running_cpu != per_cpu->apic_id
		 || !list_empty(&current->wait_queue_node)) {
		panic(
				"sched: invalid block thread=%p state=%u owner=%u cpu=%u wait_linked=%u",
				(void *)current,
				current ? current->state : 0,
				current ? current->running_cpu : THREAD_CPU_NONE,
				per_cpu->apic_id,
				current ? !list_empty(&current->wait_queue_node) : 0);
	}

	current->state = THREAD_BLOCKED;
	current->wait_lock = wait_lock;
	current->wait_cancel = cancel;
	current->wait_cancel_context = cancel_context;
	list_append(wait_list, &current->wait_queue_node);
	ranked_spinlock_release(&sched_lock, irq_flags);
}

void sched_wait_complete_current(void) {
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	thread_t *current = per_cpu->current_thread;
	if(!current || current->state != THREAD_RUNNING
			|| current->running_cpu != per_cpu->apic_id)
		panic("sched: invalid wait completion thread=%p state=%u owner=%u cpu=%u",
			(void *)current, current ? current->state : 0,
			current ? current->running_cpu : THREAD_CPU_NONE, per_cpu->apic_id);
	current->wait_cancel = NULL;
	current->wait_cancel_context = NULL;
	ranked_spinlock_release(&sched_lock, irq_flags);
}

int sched_wait_prepare_current(uint64_t *out_generation) {
	if(!out_generation) return -EINVAL;
	thread_t *current = per_cpu->current_thread;
	if(!current) return -EPERM;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(current->state != THREAD_RUNNING
			|| current->running_cpu != per_cpu->apic_id
			|| current->wait_generation != 0) {
		ranked_spinlock_release(&sched_lock, irq_flags);
		return -EBUSY;
	}
	ranked_spinlock_release(&sched_lock, irq_flags);

	uint64_t generation;
	int ret = wait_registration_prepare(&current->wait_registration,
		&generation);
	if(ret != 0) return ret;

	irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(current != per_cpu->current_thread
			|| current->state != THREAD_RUNNING
			|| current->running_cpu != per_cpu->apic_id
			|| current->wait_generation != 0)
		panic("sched: wait prepare lost current ownership");
	current->wait_generation = generation;
	ranked_spinlock_release(&sched_lock, irq_flags);
	*out_generation = generation;
	return 0;
}

bool sched_wait_abort_current(uint64_t generation) {
	thread_t *current = per_cpu->current_thread;
	if(!current || generation == 0) return false;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	bool valid = current->state == THREAD_RUNNING
		&& current->running_cpu == per_cpu->apic_id
		&& current->wait_generation == generation;
	wait_token_object_t *token = valid ? current->wait_token : NULL;
	ranked_spinlock_release(&sched_lock, irq_flags);
	if(!valid) return false;
	bool aborted = wait_registration_abort_prepare(&current->wait_registration,
		generation);
	if(!aborted) return false;
	thread_wait_cleanup_t cleanup = current->wait_cleanup;
	if(cleanup) cleanup(current->wait_cleanup_context, generation);
	if(token) {
		while(!wait_token_object_unlink_registration(token,
				&current->wait_registration, generation))
			asm volatile("pause");
	}
	irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(current != per_cpu->current_thread || current->wait_generation != generation)
		panic("sched: wait abort lost current ownership");
	current->wait_generation = 0;
	current->wait_token = NULL;
	current->wait_cleanup = NULL;
	current->wait_cleanup_context = NULL;
	ranked_spinlock_release(&sched_lock, irq_flags);
	return aborted;
}

static bool sched_wait_retain_thread(void *context) {
	thread_t *thread = context;
	return thread && kobject_try_get(&thread->object);
}

static void sched_wait_release_thread(void *context) {
	thread_t *thread = context;
	if(thread) kobject_put(&thread->object);
}

static void sched_wait_token_wake(void *context, uint64_t generation) {
	(void)sched_wait_wake(context, generation);
}

int sched_wait_link_token_current(uint64_t generation,
		wait_token_object_t *token) {
	thread_t *current = per_cpu->current_thread;
	if(!current || !token || generation == 0) return -EINVAL;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	bool valid = current->state == THREAD_RUNNING
		&& current->running_cpu == per_cpu->apic_id
		&& current->wait_generation == generation && !current->wait_token;
	ranked_spinlock_release(&sched_lock, irq_flags);
	if(!valid) return -EBUSY;
	int ret = wait_token_object_link_registration(token,
		&current->wait_registration, generation, sched_wait_token_wake, current,
		sched_wait_retain_thread, sched_wait_release_thread);
	if(ret != 0) return ret;
	irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(current != per_cpu->current_thread || current->wait_generation != generation
			|| current->wait_token)
		panic("sched: token link lost current ownership");
	current->wait_token = token;
	ranked_spinlock_release(&sched_lock, irq_flags);
	return 0;
}

int sched_wait_set_cleanup_current(uint64_t generation, uint32_t cleanup_bits,
		thread_wait_cleanup_t cleanup, void *cleanup_context) {
	uint32_t external = WAIT_CLEANUP_SOURCE | WAIT_CLEANUP_DEADLINE
		| WAIT_CLEANUP_DEPENDENCY;
	thread_t *current = per_cpu->current_thread;
	if(!current || generation == 0 || !cleanup || cleanup_bits == 0
			|| (cleanup_bits & ~external))
		return -EINVAL;

	irq_flags_t flags = ranked_spinlock_acquire(&sched_lock);
	bool valid = current->state == THREAD_RUNNING
		&& current->running_cpu == per_cpu->apic_id
		&& current->wait_generation == generation
		&& !current->wait_cleanup;
	if(valid) {
		current->wait_cleanup = cleanup;
		current->wait_cleanup_context = cleanup_context;
	}
	ranked_spinlock_release(&sched_lock, flags);
	if(!valid) return -EBUSY;
	if(wait_registration_require_cleanup(&current->wait_registration,
			generation, cleanup_bits))
		return 0;

	flags = ranked_spinlock_acquire(&sched_lock);
	if(current->wait_generation == generation
			&& current->wait_cleanup == cleanup
			&& current->wait_cleanup_context == cleanup_context) {
		current->wait_cleanup = NULL;
		current->wait_cleanup_context = NULL;
	}
	ranked_spinlock_release(&sched_lock, flags);
	return -EBUSY;
}

bool sched_wait_arm_and_block_locked(uint64_t generation) {
	thread_t *current = per_cpu->current_thread;
	if(!current || generation == 0) return false;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(current->state != THREAD_RUNNING
			|| current->running_cpu != per_cpu->apic_id
			|| current->wait_generation != generation
			|| current->wait_lock != NULL
			|| !list_empty(&current->wait_queue_node))
		panic("sched: invalid registration block thread=%p generation=%lu",
			(void *)current, generation);

	bool armed = wait_registration_arm(&current->wait_registration,
		generation, current->wait_token ? &current->wait_token->token : NULL);
	if(armed && wait_registration_result(&current->wait_registration, generation)
			== WAIT_RESULT_NONE)
		current->state = THREAD_BLOCKED;
	ranked_spinlock_release(&sched_lock, irq_flags);
	return armed;
}

bool sched_wait_block_current(uint64_t generation) {
	thread_t *current = per_cpu->current_thread;
	if(!current || generation == 0) return false;
	irq_flags_t flags = ranked_spinlock_acquire(&sched_lock);
	if(current->state != THREAD_RUNNING
			|| current->running_cpu != per_cpu->apic_id
			|| current->wait_generation != generation)
		panic("sched: invalid registration deferred block thread=%p generation=%lu",
			(void *)current, generation);
	bool pending = wait_registration_result(&current->wait_registration,
		generation) == WAIT_RESULT_NONE;
	if(pending) current->state = THREAD_BLOCKED;
	ranked_spinlock_release(&sched_lock, flags);
	return pending;
}

bool sched_wait_win(thread_t *thread, uint64_t generation,
		wait_result_t result) {
	if(!thread || generation == 0) return false;
	return wait_registration_win(&thread->wait_registration, generation,
		result);
}

bool sched_wait_wake(thread_t *thread, uint64_t generation) {
	if(!thread || generation == 0
			|| wait_registration_result(&thread->wait_registration, generation)
				== WAIT_RESULT_NONE)
		return false;

	bool enqueued = false;
	bool authorized = false;
	list_node_t exit_completions;
	list_init(&exit_completions);
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(thread->wait_generation == generation) {
		authorized = true;
		if(thread->state == THREAD_BLOCKED && thread->wait_lock == NULL) {
			if(thread->terminate_requested
					|| process_state_load(thread->process) >= PROCESS_DYING) {
				thread_mark_exited_unlocked(thread, &exit_completions);
				sched_reaper_enqueue_unlocked(thread);
			} else {
				thread->state = thread->suspend_token_mask
					? THREAD_SUSPENDED : THREAD_READY;
				if(thread->state == THREAD_READY
						&& thread->running_cpu == THREAD_CPU_NONE) {
					sched_enqueue_unlocked(thread);
					enqueued = true;
				}
			}
		}
	}
	ranked_spinlock_release(&sched_lock, irq_flags);
	process_complete_exit_deferred(&exit_completions);
	if(enqueued) sched_reschedule_all();
	return authorized;
}

wait_result_t sched_wait_finish_current(uint64_t generation) {
	thread_t *current = per_cpu->current_thread;
	if(!current || generation == 0) return WAIT_RESULT_NONE;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(current->state != THREAD_RUNNING
			|| current->running_cpu != per_cpu->apic_id
			|| current->wait_generation != generation)
		panic("sched: invalid registration finish thread=%p generation=%lu",
			(void *)current, generation);
	wait_result_t result = wait_registration_result(
		&current->wait_registration, generation);
	ranked_spinlock_release(&sched_lock, irq_flags);
	if(result == WAIT_RESULT_NONE)
		panic("sched: invalid registration cleanup thread=%p generation=%lu",
			(void *)current, generation);
	sched_wait_cleanup_registration(current, generation);
	return result;
}

void sched_wake(thread_t *thread) {
	bool enqueued = false;
	list_node_t exit_completions;
	list_init(&exit_completions);
	thread_wait_cancel_t wait_cancel = NULL;
	void *wait_cancel_context = NULL;
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(thread->state != THREAD_BLOCKED) {
		panic("sched: wake non-blocked thread=%p state=%u owner=%u",
					(void *)thread,
					thread->state,
					thread->running_cpu);
	}

	list_remove(&thread->wait_queue_node);
	thread->wait_lock = NULL;
	if(thread->terminate_requested) {
		wait_cancel = thread->wait_cancel;
		wait_cancel_context = thread->wait_cancel_context;
		thread->wait_cancel = NULL;
		thread->wait_cancel_context = NULL;
		thread_mark_exited_unlocked(thread, &exit_completions);
		sched_reaper_enqueue_unlocked(thread);
		ranked_spinlock_release(&sched_lock, irq_flags);
		process_complete_exit_deferred(&exit_completions);
		if(wait_cancel) wait_cancel(wait_cancel_context);
		return;
	}
	thread->state = thread->suspend_token_mask
		? THREAD_SUSPENDED : THREAD_READY;
	if(thread->state == THREAD_READY && thread->running_cpu == THREAD_CPU_NONE) {
		sched_enqueue_unlocked(thread);
		enqueued = true;
	}
	ranked_spinlock_release(&sched_lock, irq_flags);
	process_complete_exit_deferred(&exit_completions);

	if(enqueued)
		apic_ipi_broadcast_excluding_self(INTERRUPT_VECTOR_SCHED_RESCHEDULE);
}

bool sched_wake_one(list_node_t *wait_list) {
	if(!wait_list) panic("sched: invalid wake list");
	if(list_empty(wait_list)) return false;

	thread_t *thread = container_of(wait_list->next,
		thread_t, wait_queue_node);
	sched_wake(thread);
	return true;
}

void sched_wake_all(list_node_t *wait_list) {
	while(sched_wake_one(wait_list)) {}
}

static thread_t *sched_pick_next_unlocked(list_node_t *exit_completions) {
	while(ready_bitmap != 0) {
		uint32_t prio;
		if(sched_prio_remain > 0 && (ready_bitmap & BIT(sched_prio_active))) {
			prio = sched_prio_active;
			--sched_prio_remain;
		} else {
			// 默认选择最高优先级 配额耗尽时尝试给较低级一次机会
			prio = __builtin_ctz(ready_bitmap);

			if(sched_prio_remain == 0) {
				for(uint32_t candidate = sched_prio_active + 1;
						candidate < PRIORITY_LEVELS;
						candidate++) {
					if(ready_bitmap & BIT(candidate)) {
						prio = candidate;
						break;
					}
				}
			}

			sched_activate_prio(prio);
			--sched_prio_remain;
		}

		thread_t *new_thread = NULL;
		list_node_t *node;
		while((node = list_pop(&ready_queues[prio])) != NULL) {
			thread_t *thread = container_of(node, thread_t, run_queue_node);
			if(thread->state != THREAD_READY) continue;

			if(thread->running_cpu != THREAD_CPU_NONE) {
				panic("sched: ready thread=%p still owned by cpu=%u",
							(void *)thread,
							thread->running_cpu);
			}

			if(process_state_load(thread->process) >= PROCESS_DYING) {
				thread_mark_exited_unlocked(thread, exit_completions);
				sched_reaper_enqueue_unlocked(thread);
				continue;
			}

			new_thread = thread;
			break;
		}

		if(list_empty(&ready_queues[prio])) ready_bitmap &= ~BIT(prio);

		if(new_thread) return new_thread;
	}

	return NULL;
}

static void sched_reaper_enqueue_unlocked(thread_t *thread) {
	if(thread->reaper_queued) return;

	irq_flags_t irq_flags = irq_spinlock_acquire(&reaper_lock);
	thread->reaper_queued = true;
	list_append(&reaper_queue, &thread->reap_queue_node);
	reaper_queue_length++;
	irq_spinlock_release(&reaper_lock, irq_flags);
}

static struct intr_regs_frame *sched_irq_handler(struct intr_regs_frame *frame,
																								 void *data) {
	sched_entry_reason_t reason = (sched_entry_reason_t)(uintptr_t)data;
	cpu_t *cpu = (cpu_t *)per_cpu;
	thread_t *current = cpu->current_thread;
	thread_wait_cancel_t wait_cancel = NULL;
	void *wait_cancel_context = NULL;
	thread_t *blocked_termination = NULL;
	list_node_t exit_completions;
	list_init(&exit_completions);
#ifdef QEMU_INTEGRATION_TEST
	integration_test_inject(TEST_INJECT_SCHED_PREPARE);
#endif
	sched_transition(cpu, CPU_SCHED_OUTSIDE, CPU_SCHED_PREPARE);
	if(reason == SCHED_ENTRY_TIMER)
		(void)deadline_process_expired(clocksource_ns());

	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	sched_finish_pending_unlocked(cpu, &wait_cancel, &wait_cancel_context,
		&blocked_termination, &exit_completions);

	if(current) {
		if(current->running_cpu != cpu->apic_id) {
			panic("sched: current thread=%p owner=%u on cpu=%u",
						(void *)current,
						current->running_cpu,
						cpu->apic_id);
		}

		current->saved_context = frame;
		current->retire_cpu = cpu->apic_id;
		current->retire_switch_generation = atomic_load(
			&cpu->switch_generation, ATOMIC_RELAXED) + 2;
		if(cpu->sched_prev_thread)
			panic("sched: overwriting pending thread cpu=%u previous=%p current=%p",
				cpu->apic_id, (void *)cpu->sched_prev_thread, (void *)current);
		/*
		 * Retain ownership until the assembly return path has committed
		 * current_thread/CR3.  Publishing READY here lets another CPU run the
		 * same kernel stack while this CPU is still restoring from it.
		 */
		cpu->sched_prev_thread = current;
		} else {
			if(frame->cr3 != g_kernel_pgd_paddr)
				panic("sched: idle entry has non-kernel cr3=%lx kernel=%lx",
					frame->cr3, g_kernel_pgd_paddr);
			memcpy(&cpu->sched_idle_context, frame,
				sizeof(cpu->sched_idle_context));
			memcpy(cpu->sched_idle_fx_state, frame->fx_state,
				FXSAVE_AREA_SIZE);
			cpu->sched_idle_context.fx_state = cpu->sched_idle_fx_state;
			cpu->sched_idle_frame = &cpu->sched_idle_context;
		}

	if(reason == SCHED_ENTRY_YIELD) sched_prio_remain = 0;

	sched_transition(cpu, CPU_SCHED_PREPARE, CPU_SCHED_PICK);
	thread_t *next;
	while((next = sched_pick_next_unlocked(&exit_completions)) != NULL) {
		address_space_t *next_as = &next->process->address_space;
		if(next_as == cpu->active_address_space
				|| address_space_try_reserve_active(next_as))
			break;
		thread_mark_exited_unlocked(next, &exit_completions);
		sched_reaper_enqueue_unlocked(next);
	}
	if(!next) {
		cpu->sched_next_thread = NULL;
		cpu->sched_next_address_space = NULL;
		cpu->sched_prev_address_space = cpu->active_address_space;

		struct intr_regs_frame *idle_frame = cpu->sched_idle_frame;
		if(!idle_frame && frame->cr3 != g_kernel_pgd_paddr)
			panic("sched: no idle frame while leaving user address space");
		ranked_spinlock_release(&sched_lock, irq_flags);
		process_complete_exit_deferred(&exit_completions);
		sched_finish_blocked_termination(blocked_termination);
		if(wait_cancel) wait_cancel(wait_cancel_context);
		struct intr_regs_frame *commit_frame = idle_frame ? idle_frame : frame;
		sched_validate_commit(cpu, commit_frame);
#ifdef QEMU_INTEGRATION_TEST
		integration_test_inject(TEST_INJECT_SCHED_COMMIT);
#endif
		sched_transition(cpu, CPU_SCHED_PICK, CPU_SCHED_COMMIT);
		return commit_frame;
	}

	next->state = THREAD_RUNNING;
	next->running_cpu = cpu->apic_id;
	cpu->sched_next_thread = next;
	cpu->sched_next_address_space = &next->process->address_space;
	cpu->sched_prev_address_space = cpu->active_address_space;

	if(!next->saved_context)
		panic("sched: selected thread=%p has no saved context", (void *)next);

	/* iret 只能恢复用户入口，或线程进入 syscall/中断后保存的内核入口。 */
	bool resumes_user_entry = next->saved_context->cs == GDT_USER_CS_SELECTOR
														&& next->saved_context->ss == GDT_USER_DS_SELECTOR;
	bool resumes_kernel_entry = next->saved_context->cs == GDT_KERNEL_CS_SELECTOR;
	if((!resumes_user_entry && !resumes_kernel_entry)
		 || next->saved_context->rip == 0) {
		panic("sched: selected thread=%p has invalid context frame=%p "
					"cs=%lx ss=%lx rip=%lx rsp=%lx",
					(void *)next,
					(void *)next->saved_context,
					next->saved_context->cs,
					next->saved_context->ss,
					next->saved_context->rip,
					next->saved_context->rsp);
	}

	next->saved_context->cr3 =
			vmem_strip_mask((uintptr_t)next->process->address_space.pgd);
	cpu->tss.rsp[0] = next->stack_top;

	struct intr_regs_frame *next_frame = next->saved_context;
	ranked_spinlock_release(&sched_lock, irq_flags);
	process_complete_exit_deferred(&exit_completions);
	sched_finish_blocked_termination(blocked_termination);
	if(wait_cancel) wait_cancel(wait_cancel_context);
	sched_validate_commit(cpu, next_frame);
#ifdef QEMU_INTEGRATION_TEST
	integration_test_inject(TEST_INJECT_SCHED_COMMIT);
#endif
	sched_transition(cpu, CPU_SCHED_PICK, CPU_SCHED_COMMIT);
#ifdef QEMU_INTEGRATION_TEST
	qemu_test_sched_commit_hook();
#endif
	return next_frame;
}

struct intr_regs_frame *sched_defer_user_return(
		struct intr_regs_frame *current_frame) {
	return sched_irq_handler(current_frame,
		(void *)(uintptr_t)SCHED_ENTRY_RESCHEDULE);
}

struct intr_regs_frame *sched_abort_user_commit(
		struct intr_regs_frame *rejected_frame) {
	cpu_t *cpu = (cpu_t *)per_cpu;
	list_node_t exit_completions;
	list_init(&exit_completions);
	sched_transition(cpu, CPU_SCHED_COMMIT, CPU_SCHED_PICK);

	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	thread_t *next = cpu->sched_next_thread;
	address_space_t *next_as = cpu->sched_next_address_space;
	if(!next || !next_as || rejected_frame != next->saved_context
			|| next_as != &next->process->address_space
			|| next->state != THREAD_RUNNING
			|| next->running_cpu != cpu->apic_id)
		panic("sched: invalid user commit abort cpu=%u next=%p frame=%p",
			cpu->apic_id, (void *)next, (void *)rejected_frame);

	bool release_next_as = next_as != cpu->active_address_space;
	next->running_cpu = THREAD_CPU_NONE;
	if(next->terminate_requested
			|| process_state_load(next->process) >= PROCESS_DYING) {
		thread_mark_exited_unlocked(next, &exit_completions);
		sched_reaper_enqueue_unlocked(next);
	} else if(next->suspend_token_mask) {
		next->state = THREAD_SUSPENDED;
	} else {
		next->state = THREAD_READY;
		sched_enqueue_unlocked(next);
	}

	cpu->sched_next_thread = NULL;
	cpu->sched_next_address_space = NULL;
	struct intr_regs_frame *idle_frame = cpu->sched_idle_frame;
	if(!idle_frame)
		panic("sched: no idle frame for aborted user commit cpu=%u", cpu->apic_id);
	idle_frame->cr3 = g_kernel_pgd_paddr;
	ranked_spinlock_release(&sched_lock, irq_flags);
	process_complete_exit_deferred(&exit_completions);

	if(release_next_as) address_space_release_active(next_as);
	sched_validate_commit(cpu, idle_frame);
	sched_transition(cpu, CPU_SCHED_PICK, CPU_SCHED_COMMIT);
	return idle_frame;
}

static bool sched_thread_quiescent(thread_t *thread) {
	/*
	 * EXITED may be published while the old CPU still owns the kernel stack in
	 * the deferred switch-commit window.  running_cpu covers scheduler ownership;
	 * the generation and explicit CPU pointers cover the assembly commit window.
	 */
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	if(thread->state != THREAD_EXITED)
		panic("sched: quiescence check for non-exited thread=%p state=%u",
			(void *)thread, thread->state);
	if(thread->wait_lock != NULL || !list_empty(&thread->wait_queue_node))
		panic("sched: exited thread remains linked thread=%p wait_lock=%p "
			"wait_linked=%u", (void *)thread, (void *)thread->wait_lock,
			!list_empty(&thread->wait_queue_node));
	if(thread->wait_generation != 0
			|| (wait_registration_state(&thread->wait_registration)
				!= WAIT_REGISTRATION_IDLE
				&& wait_registration_state(&thread->wait_registration)
					!= WAIT_REGISTRATION_CONSUMED)) {
		ranked_spinlock_release(&sched_lock, irq_flags);
		return false;
	}
	bool owner_released = thread->running_cpu == THREAD_CPU_NONE;
	if(!owner_released) {
		ranked_spinlock_release(&sched_lock, irq_flags);
		return false;
	}

	if(thread->retire_cpu != THREAD_CPU_NONE) {
		cpu_t *retire_cpu = cpu_get_by_apic_id(thread->retire_cpu);
		if(!retire_cpu || atomic_load(&retire_cpu->switch_generation,
				ATOMIC_ACQUIRE) < thread->retire_switch_generation) {
			ranked_spinlock_release(&sched_lock, irq_flags);
			return false;
		}
	}
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		uint64_t generation_before = atomic_load(&cpu->switch_generation,
			ATOMIC_ACQUIRE);
		if(generation_before & 1) {
			ranked_spinlock_release(&sched_lock, irq_flags);
			return false;
		}
		thread_t *current = atomic_load(&cpu->current_thread, ATOMIC_ACQUIRE);
		thread_t *previous = atomic_load(&cpu->sched_prev_thread,
			ATOMIC_ACQUIRE);
		thread_t *next = atomic_load(&cpu->sched_next_thread, ATOMIC_ACQUIRE);
		uint64_t generation_after = atomic_load(&cpu->switch_generation,
			ATOMIC_ACQUIRE);
		if(generation_before != generation_after || (generation_after & 1)) {
			ranked_spinlock_release(&sched_lock, irq_flags);
			return false;
		}
		if(current == thread || previous == thread || next == thread) {
			ranked_spinlock_release(&sched_lock, irq_flags);
			return false;
		}
	}
	ranked_spinlock_release(&sched_lock, irq_flags);
	return true;
}

void sched_reap(size_t budget) {
	uintptr_t owner = (uintptr_t)per_cpu;
	uintptr_t expected = 0;
	bool outer = false;
	while(!atomic_compare_exchange_weak(&reaper_owner, &expected, owner,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
		if(expected == owner) break;
		expected = 0;
		asm volatile("pause");
	}
	if(expected == 0) outer = true;

	size_t object_budget = budget;
	while(budget-- > 0) {
		irq_flags_t irq_flags = irq_spinlock_acquire(&reaper_lock);
		list_node_t *node = list_pop(&reaper_queue);
		if(node) reaper_queue_length--;
		irq_spinlock_release(&reaper_lock, irq_flags);
		if(!node) break;

		thread_t *thread = container_of(node, thread_t, reap_queue_node);
		/*
		 * Wake callbacks may hold source/dependency reader references.  Never run
		 * their detach-and-drain cleanup on the callback stack: terminated formal
		 * waits are owned by this independent reaper phase instead.
		 */
		irq_flags_t sched_irq_flags = ranked_spinlock_acquire(&sched_lock);
		uint64_t wait_generation = thread->wait_generation;
		ranked_spinlock_release(&sched_lock, sched_irq_flags);
		if(wait_generation != 0)
			sched_wait_cleanup_registration(thread, wait_generation);
		if(!sched_thread_quiescent(thread)) {
			irq_flags = irq_spinlock_acquire(&reaper_lock);
			list_append(&reaper_queue, &thread->reap_queue_node);
			reaper_queue_length++;
			irq_spinlock_release(&reaper_lock, irq_flags);
			continue;
		}
		address_space_t *address_space = &thread->process->address_space;
		if(address_space_state_load(address_space) == ADDRESS_SPACE_DRAINING)
			address_space_mark_quiescent(address_space);

		process_t *process = thread->process;
		irq_flags = ranked_spinlock_acquire(&process->state_lock);
		list_remove(&thread->process_node);
		ranked_spinlock_release(&process->state_lock, irq_flags);
		paging_guarded_stack_release(&thread->kernel_stack);
		irq_flags = ranked_spinlock_acquire(&sched_lock);
		thread->state = THREAD_DEAD;
		ranked_spinlock_release(&sched_lock, irq_flags);
		atomic_store(&thread->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
		if(thread->resource_charge_held) {
			if(resource_account_debit(process->resource_account,
					RESOURCE_THREADS, 1) != 0)
				panic("sched: thread resource charge underflow");
			thread->resource_charge_held = false;
		}
		if(atomic_sub_fetch(&process->thread_count, 1, ATOMIC_ACQ_REL) == 0)
			process_retire(process);
		if(!thread->scheduler_ref_held)
			panic("sched: reaping thread without scheduler reference");
		thread->scheduler_ref_held = false;
		kobject_put(&thread->object);
		kobject_put(&process->object);
	}
	process_reap(object_budget);
	kobject_reap(object_budget);
	if(outer) atomic_store(&reaper_owner, 0, ATOMIC_RELEASE);
}

[[noreturn]] void thread_exit_current(void) {
	thread_t *current = per_cpu->current_thread;
	if(!current || current->running_cpu != per_cpu->apic_id)
		panic("sched: invalid thread exit thread=%p owner=%u cpu=%u",
					(void *)current,
					current ? current->running_cpu : THREAD_CPU_NONE,
					per_cpu->apic_id);
	list_node_t exit_completions;
	list_init(&exit_completions);
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	thread_mark_exited_unlocked(current, &exit_completions);
	ranked_spinlock_release(&sched_lock, irq_flags);
	process_complete_exit_deferred(&exit_completions);

	while(1) {
		asm volatile("int %0" : : "i"(INTERRUPT_VECTOR_SCHED_YIELD));
		asm volatile("hlt");
	}
}

struct intr_regs_frame *thread_exit_current_from_interrupt(
		struct intr_regs_frame *frame) {
	thread_t *current = per_cpu->current_thread;
	if(!frame || !current || current->running_cpu != per_cpu->apic_id)
		panic("sched: invalid interrupt thread exit frame=%p thread=%p owner=%u cpu=%u",
					(void *)frame,
					(void *)current,
					current ? current->running_cpu : THREAD_CPU_NONE,
					per_cpu->apic_id);

	/*
	 * sched_irq_handler records this (outer) frame before it observes EXITED and
	 * switches away.  Going through thread_exit_current() here would create a
	 * ring-0-only hardware frame on top of the user exception frame; such a
	 * frame has no saved RSP/SS and must not become the thread's resume context.
	 */
	list_node_t exit_completions;
	list_init(&exit_completions);
	irq_flags_t irq_flags = ranked_spinlock_acquire(&sched_lock);
	thread_mark_exited_unlocked(current, &exit_completions);
	ranked_spinlock_release(&sched_lock, irq_flags);
	process_complete_exit_deferred(&exit_completions);

	return sched_irq_handler(frame, (void *)(uintptr_t)SCHED_ENTRY_YIELD);
}

void sched_dump_thread(thread_t *thread) {
	printk("sched: dumping thread@%016lx\n", (uintptr_t)thread);
	if(thread) {
		printk("  state=%u prio=%u running_cpu=%u\n",
					 thread->state,
					 thread->priority,
					 thread->running_cpu);
		printk("  run_queue={prev=%p next=%p} wait_queue={prev=%p next=%p}\n",
					 thread->run_queue_node.prev,
					 thread->run_queue_node.next,
					 thread->wait_queue_node.prev,
					 thread->wait_queue_node.next);
		printk("  stack=[%p-%p] saved_context=%p\n",
					 (void *)thread->stack_bottom,
					 (void *)thread->stack_top,
					 (void *)thread->saved_context);
		if(thread->saved_context) {
			printk("  rip=%p rsp=%p rflags=%lx\n",
						 (void *)thread->saved_context->rip,
						 (void *)thread->saved_context->rsp,
						 thread->saved_context->rflags);
		}
	}
}

void sched_dump(void) {
	thread_t *thread = per_cpu->current_thread;
	printk("sched: current_thread=%p state=%u prio=%u owner=%u cpu=%u\n",
				 thread,
				 thread ? thread->state : 0,
				 thread ? thread->priority : 0,
				 thread ? thread->running_cpu : THREAD_CPU_NONE,
				 per_cpu->apic_id);
	sched_dump_thread(thread);
	printk("sched: ready_bitmap=%08x\n", ready_bitmap);
	for(int i = 0; i < PRIORITY_LEVELS; i++) {
		if(list_empty(&ready_queues[i])) continue;

		printk("  prio[%d]: length=%d\n", i, list_length(&ready_queues[i]));
	}
}
