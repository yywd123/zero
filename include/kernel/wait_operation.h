#pragma once

#include <kernel/resource_account.h>
#include <kernel/wait.h>
#include <utils/list.h>

struct thread;
struct wait_operation;

typedef struct wait_operation wait_operation_t;
typedef struct wait_operation_participant wait_operation_participant_t;
typedef void (*wait_operation_detach_t)(wait_operation_participant_t *participant);
typedef void (*wait_operation_release_t)(wait_operation_t *operation);

/*
 * The creator owns the initial operation reference. Each attached participant
 * owns one additional reference until exactly one detach/callback path calls
 * wait_operation_participant_settle(). Detach callbacks must not block: they
 * either settle immediately or leave ownership with an in-flight callback.
 * complete() only publishes the terminal result and queues bounded reaping;
 * release() runs after every participant, scheduler association, and explicit
 * reference has been returned, outside source locks and callback contexts.
 */

struct wait_operation_participant {
	wait_operation_t *operation;
	wait_operation_participant_t *next;
	wait_operation_detach_t detach;
	volatile uint32_t attached;
};

struct wait_operation {
	volatile uint32_t references;
	volatile uint32_t terminal_queued;
	volatile uint32_t retire_queued;
	volatile uint32_t association_put_queued;
	volatile uint32_t deferred_puts;
	volatile uint32_t participant_lock;
	volatile uint64_t terminal;
	wait_operation_participant_t *participants;
	struct thread *thread;
	resource_account_t *account;
	wait_operation_release_t release;
	size_t allocation_size;
	list_node_t terminal_node;
	list_node_t retire_node;
	list_node_t association_put_node;
};

int wait_operation_create(resource_account_t *account, size_t allocation_size,
	wait_operation_release_t release, wait_operation_t **out_operation);
bool wait_operation_get(wait_operation_t *operation);
void wait_operation_put(wait_operation_t *operation);

int wait_operation_participant_attach(wait_operation_t *operation,
	wait_operation_participant_t *participant,
	wait_operation_detach_t detach);
bool wait_operation_participant_settle(
	wait_operation_participant_t *participant);

bool wait_operation_complete(wait_operation_t *operation,
	wait_result_t result, int32_t detail);
wait_result_t wait_operation_result(const wait_operation_t *operation,
	int32_t *out_detail);

/* Scheduler-only lifetime hooks. */
int wait_operation_bind_thread(wait_operation_t *operation,
	struct thread *thread);
void wait_operation_defer_association_put(wait_operation_t *operation);

void wait_operation_reap(size_t budget);
/* Deferred wait-domain work still pending: terminal + association-put + retire
 * queue lengths, plus one if a wait reaper is currently active on any CPU. */
size_t wait_operation_pending(void);

#ifdef ZERO_HOST_TEST
typedef struct wait_operation_test_backend {
	void *(*allocate)(size_t size);
	void (*free)(void *allocation);
	/* Invoked inside wait_operation_reap after exchanging deferred_puts and
	 * before clearing association_put_queued, for deterministic handoff tests. */
	void (*reap_handoff_hook)(void);
} wait_operation_test_backend_t;

void wait_operation_set_test_backend(
	const wait_operation_test_backend_t *backend);
#endif
