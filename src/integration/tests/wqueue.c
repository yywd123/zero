#include "integration_test_cases.h"
#include "integration_test_platform.h"

#include <kernel/clocksource.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/wqueue.h>
#include <utils/debug.h>

incbin_extern(ring3_wait_hook);

typedef enum {
	WQUEUE_HOOK_NONE,
	WQUEUE_HOOK_READER,
	WQUEUE_HOOK_WRITER,
} wqueue_hook_action_t;

typedef enum {
	WAIT_RACE_WAKE,
	WAIT_RACE_DESTROY,
	WAIT_RACE_TERMINATE,
} wait_race_action_t;

static volatile uint32_t g_wqueue_hook_action;
static wq_id_t g_wqueue_hook_queue;
static ipcbuf_handle_t g_wqueue_hook_value;

bool integration_test_wqueue_yield_override(int64_t *result) {
	wqueue_hook_action_t action = atomic_load(&g_wqueue_hook_action,
		ATOMIC_ACQUIRE);
	if(action == WQUEUE_HOOK_NONE) return false;
	if(action == WQUEUE_HOOK_READER) {
		ipcbuf_handle_t value = IPCBUF_HANDLE_INVALID;
		*result = wq_dequeue(g_wqueue_hook_queue, WQ_WAIT_BLOCKING, &value);
		return true;
	}
	if(action == WQUEUE_HOOK_WRITER) {
		*result = wq_enqueue(g_wqueue_hook_queue, g_wqueue_hook_value,
			WQ_WAIT_BLOCKING);
		return true;
	}
	*result = -EINVAL;
	return true;
}

static void wait_hook_configure(wqueue_hook_action_t action, wq_id_t queue,
		ipcbuf_handle_t value) {
	g_wqueue_hook_queue = queue;
	g_wqueue_hook_value = value;
	atomic_store(&g_wqueue_hook_action, action, ATOMIC_RELEASE);
}

static void wait_until_thread_blocked(thread_t *thread) {
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(thread) != THREAD_BLOCKED
			&& clocksource_ns() < deadline)
		asm volatile("hlt");
	if(thread_state_load(thread) != THREAD_BLOCKED)
		panic("test: wait hook thread did not block state=%u",
			thread_state_load(thread));
	atomic_store(&g_wqueue_hook_action, WQUEUE_HOOK_NONE, ATOMIC_RELEASE);
}

static int64_t run_wqueue_blocked_case(bool writer,
		wait_race_action_t action) {
	wq_id_t queue;
	if(wq_create(1, &queue) != 0)
		panic("test: blocked wqueue create failed");
	if(writer && wq_enqueue(queue, 11, WQ_WAIT_NONBLOCKING) != 0)
		panic("test: blocked writer prefill failed");

	wait_hook_configure(writer ? WQUEUE_HOOK_WRITER : WQUEUE_HOOK_READER,
		queue, 22);
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_wait_hook, incbin_sizeof(ring3_wait_hook), &process);
	if(thread_start(thread) != 0)
		panic("test: blocked waiter thread_start failed");
	wait_until_thread_blocked(thread);

	bool queue_destroyed = false;
	if(action == WAIT_RACE_WAKE) {
		ipcbuf_handle_t value = IPCBUF_HANDLE_INVALID;
		if(writer) {
			if(wq_dequeue(queue, WQ_WAIT_NONBLOCKING, &value) != 0
					|| value != 11)
				panic("test: blocked writer wake failed");
		} else if(wq_enqueue(queue, 22, WQ_WAIT_NONBLOCKING) != 0) {
			panic("test: blocked reader wake failed");
		}
	} else if(action == WAIT_RACE_DESTROY) {
		if(wq_destroy(queue) != 0)
			panic("test: blocked waiter destroy failed");
		queue_destroyed = true;
	} else if(thread_terminate(thread) != 0) {
		panic("test: blocked waiter terminate failed");
	}

	int64_t status = integration_test_platform_wait_process_death(process);
	if(status == -EAGAIN) panic("test: blocked waiter process timeout");
	if(action == WAIT_RACE_DESTROY) {
		if(status != -EPIPE)
			panic("test: destroyed waiter status=%ld", status);
	} else if(status != 0) {
		panic("test: resumed/terminated waiter status=%ld", status);
	}

	if(action == WAIT_RACE_WAKE) {
		ipcbuf_handle_t value = IPCBUF_HANDLE_INVALID;
		if(writer) {
			if(wq_dequeue(queue, WQ_WAIT_NONBLOCKING, &value) != 0
					|| value != 22)
				panic("test: resumed writer did not commit value");
		} else if(wq_dequeue(queue, WQ_WAIT_NONBLOCKING, &value) != -EAGAIN) {
			panic("test: resumed reader did not consume value");
		}
	}

	if(!queue_destroyed && wq_destroy(queue) != 0)
		panic("test: blocked waiter cleanup destroy failed");
	kobject_put(&thread->object);
	kobject_put(&process->object);
	return 0;
}

static int64_t test_wqueue_blocked_races(void) {
	for(uint32_t writer = 0; writer < 2; writer++) {
		if(run_wqueue_blocked_case(writer, WAIT_RACE_WAKE) != 0
				|| run_wqueue_blocked_case(writer, WAIT_RACE_DESTROY) != 0
				|| run_wqueue_blocked_case(writer, WAIT_RACE_TERMINATE) != 0)
			return -EINVAL;
	}
	return 0;
}

static int64_t test_wqueue_lifecycle(void) {
	wq_id_t first;
	if(wq_create(2, &first) != 0) panic("test: wqueue create failed");
	ipcbuf_handle_t value = IPCBUF_HANDLE_INVALID;
	if(wq_dequeue(first, WQ_WAIT_NONBLOCKING, &value) != -EAGAIN
			|| value != IPCBUF_HANDLE_INVALID
			|| wq_enqueue(first, 11, WQ_WAIT_NONBLOCKING) != 0
			|| wq_enqueue(first, 22, WQ_WAIT_NONBLOCKING) != 0
			|| wq_enqueue(first, 33, WQ_WAIT_NONBLOCKING) != -EAGAIN)
		panic("test: wqueue empty/full contract failed");
	if(wq_dequeue(first, WQ_WAIT_NONBLOCKING, &value) != 0 || value != 11
			|| wq_dequeue(first, WQ_WAIT_NONBLOCKING, &value) != 0
			|| value != 22)
		panic("test: wqueue FIFO contract failed");
	if(wq_destroy(first) != 0
			|| wq_enqueue(first, 44, WQ_WAIT_NONBLOCKING) != -EBADF)
		panic("test: destroyed wqueue ID remained valid");
	wq_id_t second;
	if(wq_create(1, &second) != 0 || second == first
			|| wq_destroy(second) != 0)
		panic("test: wqueue slot generation did not advance");
	return 0;
}

int64_t integration_test_case_wqueue_blocked(void) {
	return test_wqueue_blocked_races();
}

int64_t integration_test_case_wqueue_lifecycle(void) {
	return test_wqueue_lifecycle();
}

static const integration_test_case_t tests[] = {
	{ "wqueue_blocked", integration_test_case_wqueue_blocked, 2 },
	{ "wqueue_lifecycle", integration_test_case_wqueue_lifecycle, 1 },
};

const integration_test_suite_t integration_test_wqueue_suite = {
	.name = "wqueue",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
