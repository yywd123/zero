#pragma once

#include <kernel/capability.h>
#include <kernel/kobject.h>
#include <kernel/resource_account.h>
#include <kernel/wait_operation.h>

#define CALL_COMPLETION_MAX_INLINE_BYTES 256U

typedef struct call_completion call_completion_t;
struct process;

typedef enum call_completion_terminal {
	CALL_COMPLETION_PENDING = 0,
	CALL_COMPLETION_REPLIED = 1,
	CALL_COMPLETION_CANCELED = 2,
	CALL_COMPLETION_TIMED_OUT = 3,
	CALL_COMPLETION_SERVER_DEAD = 4,
	CALL_COMPLETION_SERVER_DROPPED = 5,
} call_completion_terminal_t;

typedef struct call_completion_record {
	call_completion_terminal_t terminal;
	int32_t error;
	int64_t status;
	uint32_t inline_length;
	uint8_t inline_bytes[CALL_COMPLETION_MAX_INLINE_BYTES];
} call_completion_record_t;

int call_completion_create(resource_account_t *account,
	call_completion_t **out_completion);
bool call_completion_get(call_completion_t *completion);
void call_completion_put(call_completion_t *completion);
bool call_completion_reply(call_completion_t *completion, int64_t status,
	const void *inline_bytes, uint32_t inline_length);
bool call_completion_cancel(call_completion_t *completion);
bool call_completion_timeout(call_completion_t *completion);
bool call_completion_server_dead(call_completion_t *completion);
bool call_completion_server_dropped(call_completion_t *completion);
int call_completion_read(call_completion_t *completion,
	call_completion_record_t *out_record);
int call_completion_deadline_arm(call_completion_t *completion,
	uint64_t deadline_ns);
int call_completion_deadline_reserve(call_completion_t *completion,
	uint64_t deadline_ns);
bool call_completion_accept_prepare(call_completion_t *completion,
	uint64_t now_ns);
void call_completion_accept(call_completion_t *completion);
int call_completion_server_binding_prepare(call_completion_t *completion,
	struct process *server);
int call_completion_server_binding_precommit(call_completion_t *completion);
void call_completion_server_binding_postcommit(call_completion_t *completion);
void call_completion_server_binding_abort(call_completion_t *completion);
bool call_completion_pending(call_completion_t *completion);
kobject_t *call_completion_kobject(call_completion_t *completion);
call_completion_t *call_completion_from_kobject(kobject_t *object);
capability_dependency_t *call_completion_reply_dependency(
	call_completion_t *completion);
