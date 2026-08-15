/*
 * Process 是资源和 address space 的容器，本身不等于 thread。
 *
 * 状态机:
 *   PROCESS_INERT    地址空间和初始资源正在构造,thread 尚不可运行
 *   PROCESS_ACTIVE   process 已启动,thread 可以被调度
 *   PROCESS_DYING    退出原因已经确定,不再接受新的构造操作
 *   PROCESS_FINALIZING 已取得唯一清理权，正在释放资源
 *   PROCESS_DEAD     mapping、capability table 和地址空间已释放,退出结果仍可读取
 *
 * 锁规则:
 *   state_lock  保护 process state 转换和 threads 成员关系
 *   address_space.lifecycle_lock 保护 drain/active reservation
 *   address_space.page_table_lock 保护用户页表和 mappings
 *   完整 ranked lock 顺序见 doc/implementation/concurrency.md
 *
 * 详见 doc/learning/process-and-thread.md
 */
#pragma once

#include <kernel/address_space.h>
#include <kernel/capability.h>
#include <kernel/kobject.h>
#include <kernel/lifetime_anchor.h>
#include <kernel/resource_account.h>
#include <kernel/resource_domain.h>
#include <kernel/syscall.h>
#include <kernel/wait.h>
#include <utils/list.h>
#include <utils/lock.h>
#include <utils/atomic.h>

typedef enum {
	PROCESS_INERT,
	PROCESS_ACTIVE,
	PROCESS_DYING,
	PROCESS_FINALIZING,
	PROCESS_DEAD,
} process_state_t;

struct memory_object;
struct endpoint;
struct process_construction_token;
struct wait_operation;
struct wait_operation_participant;
typedef void (*wait_operation_detach_t)(struct wait_operation_participant *);

#define PROCESS_MAX_WAITERS 64U

typedef void (*process_wait_wake_t)(void *context, wait_result_t result);

typedef struct process_waiter {
	list_node_t node;
	process_t *process;
	process_wait_wake_t wake;
	void *wake_context;
	volatile uint32_t readers;
	volatile uint32_t operation_callback_owned;
	bool attached;
	struct wait_operation *operation;
	struct wait_operation_participant *operation_participant;
} process_waiter_t;

typedef struct process_exit_info {
	uint16_t reason;
	uint32_t flags;
	uint32_t fault_vector;
	int64_t status;
	uint64_t winning_thread_identity;
	uint64_t fault_address;
	uint64_t fault_instruction_pointer;
} process_exit_info_t;

#define PROCESS_RESOURCE_ENDPOINT_FIXED RESOURCE_ENDPOINT_FIXED_BYTES
#define PROCESS_RESOURCE_QUEUED_MESSAGE RESOURCE_QUEUED_MESSAGE_BYTES
#define PROCESS_RESOURCE_WAITER RESOURCE_WAITERS
#define PROCESS_RESOURCE_DEADLINE RESOURCE_DEADLINES
#define PROCESS_RESOURCE_FUTEX_REGISTRATION RESOURCE_FUTEX_REGISTRATIONS
#define PROCESS_RESOURCE_CATEGORY_COUNT RESOURCE_CATEGORY_COUNT

struct process {
	kobject_t object;              /* process capability 与 thread ownership */
	volatile uint32_t state;
	ranked_spinlock_t wait_lock;
	list_node_t waiters;
	uint32_t waiter_count;
	ranked_spinlock_t state_lock; /* 保护 state 和 threads 成员关系 */
	address_space_t address_space;
	int64_t exit_status;
	zero_experimental_wait_process_exit_record_t exit_record;
	bool exit_record_frozen;
	volatile uint32_t thread_count;      /* 尚未完成 reaper 的全部 thread */
	volatile uint32_t live_thread_count; /* 已启动且尚未进入 EXITED 的 thread */
	list_node_t threads;         /* 所属 thread_t 的 process_node 链表 */
	lifetime_anchor_t lifetime_anchor;
	struct process_construction_token *construction_token;
	capability_table_t capabilities; /* 本 process 独立的 capability namespace */
	resource_account_t *resource_account;
	uint64_t audit_cookie;
	/* Set only while an unpublished kernel bootstrap process is constructed. */
	bool bootstrap_debug_write_authorized;
	/* Production bootstrap init death is a terminal kernel failure. */
	bool production_init_root;
	/* Armed only in the isolated acceptance-completion artifact. */
	bool production_acceptance_completion_armed;
	/* Integration-only authority; process creation never inherits it. */
	bool integration_smoke_child_factory_authorized;
	bool process_charge_held;
	list_node_t exit_completion_node;
	list_node_t reap_node;
	bool exit_completion_pending;
	bool reap_queued;
	bool reap_reference_held;
};

#define PROCESS_ALLOCATION_SIZE 2048U
static_assert(sizeof(process_t) <= PROCESS_ALLOCATION_SIZE,
	"process_t exceeds the 2048-byte allocation class");

static inline process_state_t process_state_load(const process_t *process) {
	return (process_state_t)atomic_load(&process->state, ATOMIC_ACQUIRE);
}

static inline void process_state_store(process_t *process,
	process_state_t state) {
	atomic_store(&process->state, state, ATOMIC_RELEASE);
}

/*
 * 创建新的 process 对象,处于 PROCESS_INERT 状态
 * 成功后调用者持有 *out_process
 * 返回: 0 成功,-EINVAL 参数无效,-ENOMEM 内存不足
 */
int process_create(process_t **out_process);
int process_create_in_domain(resource_domain_t *domain, uint64_t audit_cookie,
	process_t **out_process);
#if defined(QEMU_INTEGRATION_TEST) || defined(ZERO_HOST_TEST)
bool process_integration_smoke_child_debug_authorized(
	const process_t *creator, uint64_t audit_cookie);
#endif
int process_create_production_bootstrap(resource_domain_t *domain,
	uint64_t audit_cookie, process_t **out_process);

/*
 * 已废弃的内部 helper：process 激活由首个 thread_start() 原子完成，不再有
 * 对应的active syscall。
 */
int process_start(process_t *process);

/*
 * 开始退出流程,将 PROCESS_INERT/PROCESS_ACTIVE 转换为 PROCESS_DYING
 * 只有首次调用且 process 尚未退出时返回 true（改变了状态）
 * 不可重入
 */
bool process_begin_exit(process_t *process, int64_t exit_status);
bool process_begin_exit_info(process_t *process,
	const process_exit_info_t *exit_info);

/*
 * Scheduler paths may claim exit while holding sched_lock, but must defer all
 * wake-producing completion work until after dropping it. The completion list
 * owns one strong process reference per successful claim.
 */
bool process_begin_exit_deferred(process_t *process, int64_t exit_status,
	list_node_t *completions);
bool process_begin_exit_info_deferred(process_t *process,
	const process_exit_info_t *exit_info, list_node_t *completions);
void process_complete_exit_deferred(list_node_t *completions);

/*
 * 如果 process 处于 PROCESS_DYING、thread_count == 0 且 address space
 * 已经 QUIESCENT,
 * 摘除 mappings、销毁 capability table 和地址空间,转换为 PROCESS_DEAD
 * 返回: 0 成功,-EINVAL 参数无效,-EBUSY process 尚未 quiescent
 */
int process_finalize_if_quiescent(process_t *process);
void process_retire(process_t *process);
/* Last address-space active-ref handoff may race zero strong-ref ownership. */
void process_retire_after_active_release(process_t *process);
void process_reap(size_t budget);

/* 在 creator capability table 中创建一个 inert process capability。 */
int process_capability_create(process_t *creator, uint64_t rights,
	uint32_t flags, cap_handle_t *out_handle);
int64_t process_capability_create_syscall(process_t *creator,
	uintptr_t user_descriptor);
int process_capability_lookup(process_t *caller, cap_handle_t handle,
	uint64_t rights, process_t **out_process);
int process_capability_lookup_inspect(process_t *caller, cap_handle_t handle,
	uint64_t rights, process_t **out_process);
/* Caller holds process->state_lock and releases *out_token after dropping it. */
bool process_construction_commit_locked(process_t *process,
	kobject_t **out_token);

void process_waiter_init(process_waiter_t *waiter);
/* Returns 0 when attached, 1 when DEAD is already observable, or errno. */
int process_waiter_attach(process_t *process, process_waiter_t *waiter,
	process_wait_wake_t wake, void *wake_context);
void process_waiter_detach(process_waiter_t *waiter);
int process_waiter_attach_operation(process_t *process,
	process_waiter_t *waiter, struct wait_operation *operation,
	struct wait_operation_participant *participant,
	wait_operation_detach_t detach);
/* Returns true once no source callback can still use the operation. */
bool process_waiter_try_detach_operation(process_waiter_t *waiter);
bool process_wait_is_exited(process_t *process);
int process_exit_record_read(process_t *process,
	zero_experimental_wait_process_exit_record_t *out_record);

#ifdef ZERO_HOST_TEST
typedef struct process_waiter_test_backend {
	void (*lock)(void);
	void (*unlock)(void);
} process_waiter_test_backend_t;
void process_waiter_set_test_backend(
	const process_waiter_test_backend_t *backend);
#endif
