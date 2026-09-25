#include <pthread.h>

#include <kernel/deadline.h>

#include "test.h"

/* deadline 的 host 测试。原先这份测试用 wait_registration 做 fixture，
 * 而 registration 后端已退役（74fe586），所以这里按 deadline 自己的契约重写：
 * reserve → accept → try_activate 三段，加上到期处理与 detach 的边界。 */

static pthread_mutex_t deadline_mutex = PTHREAD_MUTEX_INITIALIZER;

static void deadline_test_lock(void) {
	(void)pthread_mutex_lock(&deadline_mutex);
}

static void deadline_test_unlock(void) {
	(void)pthread_mutex_unlock(&deadline_mutex);
}

typedef struct {
	uint32_t calls;
	uint64_t generation;
} expire_record_t;

static void expire_record(void *context, uint64_t generation) {
	expire_record_t *record = context;
	record->calls++;
	record->generation = generation;
}

/* reserve 的参数与状态前置条件 */
static bool test_reserve_validation(void) {
	deadline_node_t node;
	deadline_node_init(&node);
	expire_record_t record = {0};

	TEST_CHECK(deadline_reserve(NULL, 100, 1, expire_record, &record) == -EINVAL);
	TEST_CHECK(deadline_reserve(&node, UINT64_MAX, 1, expire_record,
		&record) == -EINVAL);
	TEST_CHECK(deadline_reserve(&node, 100, 0, expire_record,
		&record) == -EINVAL);
	TEST_CHECK(deadline_reserve(&node, 100, 1, NULL, &record) == -EINVAL);

	TEST_CHECK(deadline_reserve(&node, 100, 7, expire_record, &record) == 0);
	TEST_CHECK(node.state == DEADLINE_NODE_RESERVED);
	/* 已预留的节点不能再次预留 */
	TEST_CHECK(deadline_reserve(&node, 200, 8, expire_record,
		&record) == -EBUSY);

	/* 预留态的节点可以 detached 回去 */
	TEST_CHECK(deadline_detach(&node, 7));
	TEST_CHECK(node.state == DEADLINE_NODE_DETACHED);
	return true;
}

/* accept 的三条规则：generation 必须相符、必须已过时间点、必须仍在 RESERVED */
static bool test_accept_rules(void) {
	deadline_node_t node;
	deadline_node_init(&node);
	expire_record_t record = {0};

	TEST_CHECK(deadline_reserve(&node, 100, 5, expire_record, &record) == 0);
	TEST_CHECK(!deadline_accept(&node, 6, 0));        /* generation 不符 */
	TEST_CHECK(!deadline_accept(&node, 5, 100));      /* now == deadline，视为已过期 */
	TEST_CHECK(node.state == DEADLINE_NODE_RESERVED);
	TEST_CHECK(deadline_accept(&node, 5, 99));        /* 时间未到 */
	TEST_CHECK(node.state == DEADLINE_NODE_ACCEPTED);
	/* 已是 ACCEPTED，不能再 accept */
	TEST_CHECK(!deadline_accept(&node, 5, 50));
	TEST_CHECK(deadline_try_detach(&node, 5));
	return true;
}

/* attach = reserve + accept + activate，节点应进入队列；detach 后应出来 */
static bool test_attach_and_detach(void) {
	deadline_node_t node;
	deadline_node_init(&node);
	expire_record_t record = {0};

	TEST_CHECK(deadline_attach(&node, 500, 3, expire_record, &record) == 0);
	TEST_CHECK(node.state == DEADLINE_NODE_ATTACHED);
	TEST_CHECK(!list_empty(&node.queue_node));

	/* generation 不符时 detach 必须失败，且不改状态 */
	TEST_CHECK(!deadline_detach(&node, 4));
	TEST_CHECK(node.state == DEADLINE_NODE_ATTACHED);

	TEST_CHECK(deadline_detach(&node, 3));
	TEST_CHECK(node.state == DEADLINE_NODE_DETACHED);
	TEST_CHECK(list_empty(&node.queue_node));
	return true;
}

/* try_detach 与 detach 的差别：generation 不符时 try_detach 返回 true */
static bool test_try_detach_generation_mismatch(void) {
	deadline_node_t node;
	deadline_node_init(&node);
	expire_record_t record = {0};

	TEST_CHECK(deadline_attach(&node, 500, 9, expire_record, &record) == 0);
	TEST_CHECK(deadline_try_detach(&node, 10));
	TEST_CHECK(node.state == DEADLINE_NODE_ATTACHED);
	TEST_CHECK(deadline_try_detach(&node, 9));
	TEST_CHECK(node.state == DEADLINE_NODE_DETACHED);
	return true;
}

/* try_activate 只在 ACCEPTED 且 generation 相符时成功 */
static bool test_try_activate_preconditions(void) {
	deadline_node_t node;
	deadline_node_init(&node);
	expire_record_t record = {0};

	TEST_CHECK(deadline_reserve(&node, 500, 2, expire_record, &record) == 0);
	TEST_CHECK(!deadline_try_activate(&node, 2));     /* 还只是 RESERVED */
	TEST_CHECK(deadline_accept(&node, 2, 1));
	TEST_CHECK(!deadline_try_activate(&node, 3));     /* generation 不符 */
	TEST_CHECK(deadline_try_activate(&node, 2));
	TEST_CHECK(node.state == DEADLINE_NODE_ATTACHED);
	TEST_CHECK(deadline_try_detach(&node, 2));
	return true;
}

/* 到期处理：时间未到不动，到了才回调，且回调拿到正确的 generation */
static bool test_expiration(void) {
	deadline_node_t node;
	deadline_node_init(&node);
	expire_record_t record = {0};

	TEST_CHECK(deadline_attach(&node, 1000, 11, expire_record, &record) == 0);

	TEST_CHECK(deadline_process_expired(999) == 0);    /* 未到 */
	TEST_CHECK(record.calls == 0);
	TEST_CHECK(node.state == DEADLINE_NODE_ATTACHED);

	TEST_CHECK(deadline_process_expired(1000) == 1);   /* 到点 */
	TEST_CHECK(record.calls == 1);
	TEST_CHECK(record.generation == 11);
	TEST_CHECK(node.state == DEADLINE_NODE_DETACHED);

	/* 再跑一次不应重复回调 */
	TEST_CHECK(deadline_process_expired(2000) == 0);
	TEST_CHECK(record.calls == 1);
	return true;
}

/* 队列按 deadline_ns 有序：先到期的先被处理 */
static bool test_expiration_order(void) {
	deadline_node_t late, early;
	deadline_node_init(&late);
	deadline_node_init(&early);
	expire_record_t late_record = {0}, early_record = {0};

	TEST_CHECK(deadline_attach(&late, 2000, 21, expire_record, &late_record) == 0);
	TEST_CHECK(deadline_attach(&early, 1000, 22, expire_record,
		&early_record) == 0);

	TEST_CHECK(deadline_process_expired(1500) == 1);
	TEST_CHECK(early_record.calls == 1 && late_record.calls == 0);

	TEST_CHECK(deadline_process_expired(2500) == 1);
	TEST_CHECK(late_record.calls == 1);
	return true;
}

/* budget 版本：一次只处理指定数量，并报告是否还有已到期的 */
static bool test_expire_budget(void) {
	deadline_node_t a, b;
	deadline_node_init(&a);
	deadline_node_init(&b);
	expire_record_t ra = {0}, rb = {0};

	TEST_CHECK(deadline_attach(&a, 100, 31, expire_record, &ra) == 0);
	TEST_CHECK(deadline_attach(&b, 200, 32, expire_record, &rb) == 0);

	bool more = false;
	TEST_CHECK(deadline_process_expired_budget(300, 1, &more) == 1);
	TEST_CHECK(more);                    /* 还有一个已到期 */
	TEST_CHECK(deadline_process_expired_budget(300, 1, &more) == 1);
	TEST_CHECK(!more);
	TEST_CHECK(ra.calls == 1 && rb.calls == 1);
	return true;
}

bool deadline_test(void) {
	const deadline_test_backend_t backend = {
		.lock = deadline_test_lock,
		.unlock = deadline_test_unlock,
	};
	deadline_set_test_backend(&backend);
	deadline_init();

	TEST_CHECK(test_reserve_validation());
	TEST_CHECK(test_accept_rules());
	TEST_CHECK(test_attach_and_detach());
	TEST_CHECK(test_try_detach_generation_mismatch());
	TEST_CHECK(test_try_activate_preconditions());
	TEST_CHECK(test_expiration());
	TEST_CHECK(test_expiration_order());
	TEST_CHECK(test_expire_budget());

	deadline_set_test_backend(NULL);
	return true;
}
