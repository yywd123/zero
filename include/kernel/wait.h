#pragma once

#include <utils/atomic.h>
#include <utils/lock.h>

struct wait_operation;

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
	uintptr_t wake;
	uintptr_t wake_context;
	uintptr_t release_context;
	uintptr_t operation;
	uint32_t operation_claim;
	uint32_t operation_readers;
	uintptr_t operation_release_pending;
} wait_token_t;

void wait_token_init(wait_token_t *token);
int wait_token_bind(wait_token_t *token);
int wait_token_cancel(wait_token_t *token);
int wait_token_revoke(wait_token_t *token);
/* CONDITION 表示 operation 提交（registration 后端已移除，见 wait.c 文件头）。 */
bool wait_token_finish(wait_token_t *token, wait_result_t result);
wait_token_state_t wait_token_state(const wait_token_t *token);
bool wait_token_consume(wait_token_t *token);
int wait_token_link_operation(wait_token_t *token,
	struct wait_operation *operation);
bool wait_token_unlink_operation(wait_token_t *token,
	struct wait_operation *operation);
