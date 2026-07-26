/*
 * 调度器 API 与线程定义
 *
 * thread_t 表示 ring 3 用户线程的内核记录。它不是 ring 0 kernel thread。
 * ring 3 thread 可能在 syscall 中阻塞，此时 saved_context 是 ring 0 恢复点。
 *
 * CPU ownership 不变量:
 *   ready queue 成员必须是 THREAD_READY 且 running_cpu == THREAD_CPU_NONE
 *   running_cpu != THREAD_CPU_NONE 时 thread 不在 ready queue，kernel stack 仍由该
 *   CPU 保守占有。prepare 到 deferred finish 的提交窗口内，BLOCKED/EXITED thread
 *   也可能暂时保留 owner。
 *   进入 syscall 或 fault 的 ring 0 路径时不会失去 ownership。
 *
 * 每个 list_node_t 分别属于不同队列:
 *   run_queue_node    ready queue（等待调度）
 *   wait_queue_node   等待队列（阻塞在某个条件上）
 *   reap_queue_node   reaper 队列（等待回收）
 *
 * 当前调度器实现位于 src/arch/x86_64/kernel/sched.c（依赖 x86 interrupt frame 布局）
 * 详见 doc/learning/scheduler.md
 */
#pragma once

#include <utils/list.h>
#include <kernel/intr.h>
#include <kernel/paging.h>
#include <kernel/process.h>
#include <kernel/wait.h>

#define PRIORITY_LEVELS 32
#define PRIORITY_HIGH    0    /* 最高优先级 */
#define PRIORITY_DEFAULT 16
#define PRIORITY_LOW     31   /* 最低优先级 */
#define THREAD_CPU_NONE UINT32_MAX  /* thread 不在任何 CPU 上 */
#define THREAD_SUSPEND_TOKEN_SLOTS 8
#define THREAD_SUSPEND_GENERATION_MAX INT32_MAX

typedef uint64_t thread_suspend_token_t;
typedef void (*thread_wait_cancel_t)(void *context);
typedef wait_cleanup_t thread_wait_cleanup_t;

typedef enum {
	THREAD_INERT,    /* 已构造但尚未首次启动 */
	THREAD_READY,    /* 在 run queue 中等待调度 */
	THREAD_RUNNING,  /* 正在某 CPU 上执行 */
	THREAD_BLOCKED,  /* 在等待队列中等待唤醒 */
	THREAD_SUSPENDED,/* 存在至少一个 suspend token */
	THREAD_EXITED,   /* 已退出,等待 reaper 回收 */
	THREAD_DEAD,     /* scheduler 资源已回收，仅保留 kobject record */
} thread_state_t;

typedef enum {
	SCHED_ENTRY_TIMER,       /* 定时器到期 */
	SCHED_ENTRY_YIELD,       /* 主动 yield */
	SCHED_ENTRY_RESCHEDULE,  /* 远程 reschedule IPI */
} sched_entry_reason_t;

typedef struct thread_start_context {
	uintptr_t instruction_pointer;  /* ring 3 入口 RIP */
	uintptr_t stack_pointer;        /* ring 3 初始 RSP */
	uintptr_t stack_base;           /* 4K 对齐的栈底 */
	size_t stack_size;              /* 4K 对齐的栈大小 */
	uint64_t initial_argument0;
	uint64_t initial_argument1;
	uintptr_t fs_base;
} thread_start_context_t;

struct wait_token_object;

typedef struct thread {
	kobject_t object;                  /* thread capability 与 scheduler 引用 */
	list_node_t run_queue_node;     /* ready queue 链表节点 */
	thread_state_t state;
	uint32_t running_cpu;           /* 占有该 thread 的 CPU APIC ID */
	uint8_t priority;               /* 调度优先级 (0=最高, 31=最低) */
	struct intr_regs_frame *saved_context;  /* 中断栈帧快照,用于 context switch */
	list_node_t wait_queue_node;    /* 等待队列链表节点 */
	ranked_spinlock_t *wait_lock;   /* BLOCKED 时保护 wait_queue_node 的条件锁 */
	thread_wait_cancel_t wait_cancel;
	void *wait_cancel_context;
	wait_registration_t wait_registration; /* 每 thread 唯一通用等待登记 */
	uint64_t wait_generation;       /* 当前 scheduler-owned generation */
	struct wait_token_object *wait_token; /* link reference owns token lifetime */
	thread_wait_cleanup_t wait_cleanup; /* external detach outside sched_lock */
	void *wait_cleanup_context;
	process_t *process;             /* 所属 process */
	list_node_t process_node;       /* owning process 的 threads 链表节点 */
	uintptr_t stack_bottom;         /* 内核栈起始（usable） */
	uintptr_t stack_top;            /* 内核栈结束（RSP0） */
	uintptr_t user_stack_base;      /* 首次启动时最终重验的用户栈范围 */
	size_t user_stack_size;
	uintptr_t user_fs_base;         /* V1 is zero; V2 is restored on user return. */
	guarded_stack_mapping_t kernel_stack; /* 两侧带 guard page 的内核栈 */
	list_node_t reap_queue_node;    /* reaper 队列链表节点 */
	bool reaper_queued;             /* 是否已加入 reaper 队列 */
	bool scheduler_ref_held;        /* 已 start/terminate 后由 reaper 释放 */
	bool exit_accounted;            /* 是否已从 process live_thread_count 扣除 */
	bool terminate_requested;       /* 在 owning CPU 或 wake 路径进入 EXITED */
	bool resource_charge_held;
	/* 以下 suspend/terminate 协议字段全部由 sched_lock 保护，不做无锁读取。 */
	uint8_t suspend_token_mask;      /* 每一位表示一个仍有效的暂停原因 */
	uint8_t suspend_generation_exhausted_mask; /* generation 耗尽后永久 retire */
	uint32_t suspend_generations[THREAD_SUSPEND_TOKEN_SLOTS];
	uint32_t suspend_request_generation; /* 最近一次远端暂停请求 */
	uint32_t suspend_ack_generation;     /* owning CPU 已停止到的请求 */
	uint32_t retire_cpu;                 /* 必须完成 switch commit 的原 CPU */
	uint64_t retire_switch_generation;   /* 栈可释放所需的 commit generation */
} thread_t;

/* 全局调度器初始化注册 timer/yield/reschedule 中断向量 */
void sched_init(void);

/* 每 CPU 调度器初始化设置 idle 状态并标记 CPU_STARTED */
void sched_init_cpu(void);

/*
 * 创建可调度的 ring 3 thread。ring 0 执行仅在该 thread 处理 syscall、
 * 异常或中断时发生——不存在独立的 ring 0 kernel thread
 * 调用前必须验证 start_context 中的地址映射和权限
 *
 * process 处于 INERT 或 ACTIVE 时都可创建 thread。新 thread 保持 INERT，
 * 调用者显式 thread_start() 后才进入 ready queue。
 * 成功时调用者持有一个 creator strong reference，必须在完成 capability 安装或其他
 * ownership 转移后调用 kobject_put()。thread_start()/inert terminate 会另取一份由
 * scheduler reaper 释放的生命周期引用。
 *
 * 返回: 0 成功,-EINVAL 参数无效,-EFAULT 映射/权限不足,
 *       -EPERM process 正在退出,-ENOMEM 内存不足
 */
int thread_create(process_t *process, const thread_start_context_t *start_context, thread_t **out_thread);

/*
 * 将 INERT thread 原子转换为 READY 并加入 ready queue；首次启动只能成功一次。
 * process 尚为 INERT 时，同一提交会将其转换为 ACTIVE。入口和用户栈映射在
 * page_table_lock 下最终重验，映射变更与启动提交具有明确先后关系。
 */
int thread_start(thread_t *thread);

/*
 * 每次 suspend 返回独立 token。只有释放最后一个有效 token 后 thread 才恢复。
 * token 带 generation，重复 resume 或使用旧 token 会返回 -ESTALE。
 * 对远端 RUNNING thread，返回前等待 owning CPU 在调度安全点确认停止。
 * 不接受暂停当前 thread，返回 -EDEADLK；调用者应使用阻塞或 yield 协议。
 */
int thread_suspend(thread_t *thread, thread_suspend_token_t *out_token);
int thread_resume(thread_t *thread, thread_suspend_token_t token);
int thread_terminate(thread_t *thread);
/* 请求 process 的全部 thread 退出，包括 INERT 和 BLOCKED thread。 */
void sched_terminate_process_threads(process_t *process);
thread_state_t thread_state_load(thread_t *thread);

int thread_capability_create(process_t *caller, cap_handle_t process_handle,
	const thread_start_context_t *start_context, uint64_t rights,
	uint32_t flags, cap_handle_t *out_handle);
int thread_capability_lookup(process_t *caller, cap_handle_t handle,
	uint64_t rights, thread_t **out_thread);
int thread_capability_lookup_inspect(process_t *caller, cap_handle_t handle,
	uint64_t rights, thread_t **out_thread);

/* 当前 thread 主动让出 CPU */
void sched_yield(void);
void sched_reschedule_all(void);
void sched_dump_thread(thread_t *thread);
void sched_dump(void);

/*
 * 当前 thread 退出不会返回到调用者
 * 参数 process 和 kernel stack 的回收由 deferred reaper 完成
 */
[[noreturn]] void thread_exit_current(void);

/*
 * Terminate the current thread while already handling an interrupt/exception.
 * The supplied frame is consumed by the scheduler; callers must return the
 * replacement frame from their interrupt handler instead of nesting another
 * software interrupt.
 */
struct intr_regs_frame *thread_exit_current_from_interrupt(
		struct intr_regs_frame *frame);
/* 撤销尚未由汇编提交的 next selection，并改为提交 idle context。 */
struct intr_regs_frame *sched_abort_user_commit(
	struct intr_regs_frame *rejected_frame);
/* 当前 user return 被 destructive writer 阻挡时，转入正常 reschedule。 */
struct intr_regs_frame *sched_defer_user_return(
	struct intr_regs_frame *current_frame);

/*
 * 将当前 thread 阻塞在 wait_list 上
 * 调用者必须持有等待条件的锁：先检查条件,再调用本函数,
 * 然后释放锁并 sched_yield()。被唤醒后必须重新检查条件。
 */
void sched_block_current_on_locked(list_node_t *wait_list,
	ranked_spinlock_t *wait_lock, thread_wait_cancel_t cancel,
	void *cancel_context);
void sched_wait_complete_current(void);

/*
 * 通用 registration 阻塞协议，不绑定具体 source：
 *   prepare 在锁外取得当前 thread 的唯一 generation；
 *   调用者持有 source lock 完成 source 登记后调用 arm_and_block_locked；
 *   winner 通过 sched_wait_win() 取得唯一 wake authorization；
 *   授权持有者调用 sched_wait_wake()，其 runnable commit 可安全重复；
 *   thread 恢复后调用 sched_wait_finish_current() 取得结果并释放 ownership。
 */
int sched_wait_prepare_current(uint64_t *out_generation);
bool sched_wait_abort_current(uint64_t generation);
int sched_wait_link_token_current(uint64_t generation,
	struct wait_token_object *token);
int sched_wait_set_cleanup_current(uint64_t generation, uint32_t cleanup_bits,
	thread_wait_cleanup_t cleanup, void *cleanup_context);
bool sched_wait_arm_and_block_locked(uint64_t generation);
bool sched_wait_block_current(uint64_t generation);
bool sched_wait_win(thread_t *thread, uint64_t generation,
	wait_result_t result);
bool sched_wait_wake(thread_t *thread, uint64_t generation);
wait_result_t sched_wait_finish_current(uint64_t generation);

/* 唤醒单个 thread 并将其加入 ready queue */
void sched_wake(thread_t *thread);

/*
 * 在调用者持有 wait_list 的条件锁时唤醒队首一个 thread。
 * 返回 true 表示确实移除了一个等待登记。
 */
bool sched_wake_one(list_node_t *wait_list);

/* 唤醒 wait_list 上所有 thread 并加入 ready queue */
void sched_wake_all(list_node_t *wait_list);

/*
 * 从 reaper 队列中回收已退出的 thread
 * budget 限制单次调用的最大回收数量
 * 当 thread_count 降为 0 时自动触发 process finalization
 */
void sched_reap(size_t budget);
