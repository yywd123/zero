#pragma once

#include <utils/atomic.h>
#include <utils/lock.h>

struct wait_operation;

typedef enum {
	WAIT_REGISTRATION_IDLE,
	WAIT_REGISTRATION_PREPARING,
	WAIT_REGISTRATION_ARMED,
	WAIT_REGISTRATION_WON_CONDITION,
	WAIT_REGISTRATION_WON_TIMEOUT,
	WAIT_REGISTRATION_WON_CANCELED,
	WAIT_REGISTRATION_WON_CLOSED,
	WAIT_REGISTRATION_WON_REVOKED,
	WAIT_REGISTRATION_WON_UNMAPPED,
	WAIT_REGISTRATION_WON_THREAD_DEATH,
	WAIT_REGISTRATION_CLEANING,
	WAIT_REGISTRATION_CONSUMED,
} wait_registration_state_t;

typedef enum {
	WAIT_RESULT_NONE,
	WAIT_RESULT_CONDITION,
	WAIT_RESULT_TIMEOUT,
	WAIT_RESULT_CANCELED,
	WAIT_RESULT_CLOSED,
	WAIT_RESULT_REVOKED,
	WAIT_RESULT_UNMAPPED,
	WAIT_RESULT_THREAD_DEATH,
} wait_result_t;

enum {
	WAIT_CLEANUP_SOURCE = BIT(0),
	WAIT_CLEANUP_DEADLINE = BIT(1),
	WAIT_CLEANUP_TOKEN = BIT(2),
	WAIT_CLEANUP_DEPENDENCY = BIT(3),
	WAIT_CLEANUP_SCHEDULER = BIT(4),
};

typedef struct wait_registration {
	/* generation/state/result share one CAS domain to reject stale winners. */
	uint64_t generation_state;
	irq_spinlock_t cleanup_lock;
	uint32_t cleanup_required;
	uint32_t cleanup_claimed;
	uint32_t cleanup_completed;
} wait_registration_t;

typedef void (*wait_cleanup_t)(void *context, uint64_t generation);

#define WAIT_REGISTRATION_GENERATION_MAX ((1ULL << 48) - 1)

typedef enum {
	WAIT_TOKEN_IDLE,
	WAIT_TOKEN_BOUND,
	WAIT_TOKEN_COMPLETED,
	WAIT_TOKEN_TIMED_OUT,
	WAIT_TOKEN_CANCELED,
	WAIT_TOKEN_CLOSED,
	WAIT_TOKEN_REVOKED,
	WAIT_TOKEN_UNMAPPED,
	WAIT_TOKEN_THREAD_DEATH,
	WAIT_TOKEN_CONSUMED,
} wait_token_state_t;

typedef struct wait_token {
	uint32_t state;
	uint32_t link_claim;
	uint32_t link_readers;
	uintptr_t registration;
	uint64_t registration_generation;
	uintptr_t wake;
	uintptr_t wake_context;
	uintptr_t release_context;
	uintptr_t operation;
	uint32_t operation_claim;
	uint32_t operation_readers;
	uintptr_t operation_release_pending;
} wait_token_t;

typedef void (*wait_token_wake_t)(void *context, uint64_t generation);
typedef bool (*wait_token_retain_t)(void *context);
typedef void (*wait_token_release_t)(void *context);

#ifdef ZERO_HOST_TEST
/* wait模块内部状态机的迁移入口。**这条路径在生产上不可达**：进入状态机需要
 * `wait_registration_prepare`/`arm`，两者在生产代码中零调用；`token->registration`
 * 只由`wait_token_link_registration`写入，该函数同样零生产调用（它唯一的非测试调用者是
 * `wait_token_object_link_registration`，而那个函数也没有消费者）。所以这些函数今天只被host测试驱动。
 * 声明留在头里的唯一理由就是这个；不得因为在这里看到它们就当作模块间API使用。 */
void wait_registration_init(wait_registration_t *registration);
int wait_registration_prepare(wait_registration_t *registration,
	uint64_t *out_generation);
bool wait_registration_abort_prepare(wait_registration_t *registration,
	uint64_t generation);
bool wait_registration_arm(wait_registration_t *registration,
	uint64_t generation, wait_token_t *token);
bool wait_registration_win(wait_registration_t *registration,
	uint64_t generation, wait_result_t result);
wait_registration_state_t wait_registration_state(
	const wait_registration_t *registration);
wait_result_t wait_registration_result(
	const wait_registration_t *registration, uint64_t generation);
bool wait_registration_begin_cleanup(wait_registration_t *registration,
	uint64_t generation);
uint32_t wait_registration_claim_cleanup(wait_registration_t *registration,
	uint64_t generation, uint32_t bits);
bool wait_registration_require_cleanup(wait_registration_t *registration,
	uint64_t generation, uint32_t bits);
bool wait_registration_complete_cleanup(wait_registration_t *registration,
	uint64_t generation, uint32_t bits);
uint32_t wait_registration_run_cleanup(wait_registration_t *registration,
	uint64_t generation, uint32_t bits, wait_cleanup_t cleanup, void *context);
bool wait_registration_consume(wait_registration_t *registration,
	uint64_t generation);
#endif

void wait_token_init(wait_token_t *token);
int wait_token_bind(wait_token_t *token);
int wait_token_link_registration(wait_token_t *token,
	wait_registration_t *registration, uint64_t generation,
	wait_token_wake_t wake, void *wake_context,
	wait_token_retain_t retain_context, wait_token_release_t release_context);
bool wait_token_unlink_registration(wait_token_t *token,
	wait_registration_t *registration, uint64_t generation);
int wait_token_cancel(wait_token_t *token);
int wait_token_revoke(wait_token_t *token);
/* CONDITION here means operation commit, not a condition-only registration wake. */
bool wait_token_finish(wait_token_t *token, wait_result_t result);
wait_token_state_t wait_token_state(const wait_token_t *token);
bool wait_token_consume(wait_token_t *token);
int wait_token_link_operation(wait_token_t *token,
	struct wait_operation *operation);
bool wait_token_unlink_operation(wait_token_t *token,
	struct wait_operation *operation);
