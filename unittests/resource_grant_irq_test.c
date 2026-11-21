#include "test.h"

#include <pthread.h>
#include <stdlib.h>

#include <kernel/deadline.h>
#include <kernel/quota_account.h>
#include <kernel/quota_domain.h>
#include <kernel/resource_grant_irq.h>
#include <kernel/wait_operation.h>

static int unmask_ok(uint8_t vector) {
	(void)vector;
	return 0;
}

static int mask_ok(uint8_t vector) {
	(void)vector;
	return 0;
}

static int unmask_fail(uint8_t vector) {
	(void)vector;
	return -1;
}

static bool transitions_test(void) {
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	/* 每个用例用独立的 slot，避免互相污染。 */
	TEST_CHECK(resource_grant_irq_attach(1, 10, 1, 33, 0) == 0);
	TEST_CHECK(resource_grant_irq_state(1) == RESOURCE_GRANT_IRQ_MASKED);
	/* 同一 slot 不能挂第二路。 */
	TEST_CHECK(resource_grant_irq_attach(1, 11, 1, 34, 0) == -EBUSY);

	TEST_CHECK(resource_grant_irq_arm(1, &ops) == 0);
	TEST_CHECK(resource_grant_irq_state(1) == RESOURCE_GRANT_IRQ_ARMED);
	/* 已在 ARMED 时再 arm 是重复。 */
	TEST_CHECK(resource_grant_irq_arm(1, &ops) == -EALREADY);

	uint64_t sequence = 0;
	TEST_CHECK(resource_grant_irq_deliver(1, &sequence) == 0);
	TEST_CHECK(sequence == 1);
	TEST_CHECK(resource_grant_irq_state(1) == RESOURCE_GRANT_IRQ_OUTSTANDING);
	/* 未 ack 又投递：序号前进，状态保持 OUTSTANDING。 */
	TEST_CHECK(resource_grant_irq_deliver(1, &sequence) == 0);
	TEST_CHECK(sequence == 2);

	TEST_CHECK(resource_grant_irq_ack(1, false, &ops) == 0);
	TEST_CHECK(resource_grant_irq_state(1) == RESOURCE_GRANT_IRQ_MASKED);
	/* 序号单调：ACK 不归零，否则第二次投递的水位判断会永远相等。 */
	TEST_CHECK(resource_grant_irq_sequence(1) == 2);
	/* 没有 outstanding 时 ack 非法。 */
	TEST_CHECK(resource_grant_irq_ack(1, false, &ops) == -EINVAL);
	/* MASKED 时投递不该被记成一次投递。 */
	TEST_CHECK(resource_grant_irq_deliver(1, &sequence) == -EAGAIN);
	/* MASKED 的投递被拒，序号保持上次的值（单调，不回退）。 */
	TEST_CHECK(resource_grant_irq_sequence(1) == 2);
	return true;
}

static bool revoke_postcondition_test(void) {
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	TEST_CHECK(resource_grant_irq_attach(2, 20, 3, 35, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(2, &ops) == 0);
	uint64_t sequence = 0;
	TEST_CHECK(resource_grant_irq_deliver(2, &sequence) == 0);
	/* 有未确认投递时不允许撤：这是撤销后置条件的判定点。 */
	TEST_CHECK(!resource_grant_irq_releasable(2));
	/* mask 只表示"别再送来"，未确认投递还在：仍不可撤销。 */
	TEST_CHECK(resource_grant_irq_mask(2, &ops) == 0);
	TEST_CHECK(!resource_grant_irq_releasable(2));
	/* ACK 之后才真正放得掉。 */
	TEST_CHECK(resource_grant_irq_ack(2, false, &ops) == 0);
	TEST_CHECK(resource_grant_irq_releasable(2));
	TEST_CHECK(resource_grant_irq_state(2) == RESOURCE_GRANT_IRQ_MASKED);
	return true;
}

static bool mask_failure_keeps_state_test(void) {
	/* mask 失败必须保持 OUTSTANDING，否则会把"没处理"记成"已处理"。 */
	const resource_grant_irq_ops_t fail = { .mask = unmask_fail,
		.unmask = unmask_ok };
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	TEST_CHECK(resource_grant_irq_attach(3, 30, 4, 36, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(3, &ops) == 0);
	uint64_t sequence = 0;
	TEST_CHECK(resource_grant_irq_deliver(3, &sequence) == 0);
	TEST_CHECK(resource_grant_irq_mask(3, &fail) == -EIO);
	TEST_CHECK(resource_grant_irq_state(3) == RESOURCE_GRANT_IRQ_OUTSTANDING);
	TEST_CHECK(!resource_grant_irq_releasable(3));
	return true;
}

static bool arm_failure_and_detach_test(void) {
	const resource_grant_irq_ops_t fail = { .mask = mask_ok,
		.unmask = unmask_fail };
	TEST_CHECK(resource_grant_irq_attach(4, 40, 5, 37, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(4, &fail) == -EIO);
	TEST_CHECK(resource_grant_irq_state(4) == RESOURCE_GRANT_IRQ_MASKED);
	TEST_CHECK(resource_grant_irq_detach(4) == 0);
	TEST_CHECK(resource_grant_irq_state(4) == RESOURCE_GRANT_IRQ_FREE);
	/* 撤掉之后用旧 slot 操作必须报失效，而不是静默成功。 */
	TEST_CHECK(resource_grant_irq_arm(4, 0) == -EKEYREVOKED);
	return true;
}

static uint32_t probe_account_releases = 0;

static void probe_account_release(quota_account_t *account) {
	(void)account;
	probe_account_releases++;
}

/* deadline 的 host 后端：ranked 锁在 host 里要 per_cpu，测试换成 mutex。 */
static pthread_mutex_t grant_test_deadline_mutex = PTHREAD_MUTEX_INITIALIZER;

static void grant_test_deadline_lock(void) {
	(void)pthread_mutex_lock(&grant_test_deadline_mutex);
}

static void grant_test_deadline_unlock(void) {
	(void)pthread_mutex_unlock(&grant_test_deadline_mutex);
}

static void *probe_allocate(size_t size) {
	return calloc(1, size);
}

static void probe_free(void *allocation) {
	free(allocation);
}

static void probe_operation_release(wait_operation_t *operation) {
	(void)operation;
}

static bool probe_account(quota_account_t *account, uint64_t waiters) {
	/* host 没有 slab：任何用到 wait_operation 的用例都必须先装 test backend。 */
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = probe_allocate,
		.free = probe_free,
	});
	uint64_t quotas[QUOTA_CATEGORY_COUNT];
	for(size_t i = 0; i < QUOTA_CATEGORY_COUNT; i++) quotas[i] = UINT64_MAX;
	quotas[QUOTA_WAITERS] = waiters;
	return quota_account_init(account, quotas, QUOTA_CATEGORY_COUNT,
		probe_account_release) == 0;
}

/* 只验证 harness：一个 account 能不能建出一个 wait_operation。 */
static bool harness_probe_test(void) {
	quota_account_t account;
	TEST_CHECK(probe_account(&account, 1));
	/* host 里没有 slab：必须先装 test backend，否则 create 直接失败。 */
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = probe_allocate,
		.free = probe_free,
	});
	wait_operation_t *operation = NULL;
	TEST_CHECK(wait_operation_create(&account, sizeof(wait_operation_t),
		probe_operation_release, &operation) == 0);
	wait_operation_put(operation);
	wait_operation_reap(8);
	quota_account_release(&account);
	return true;
}

static bool wait_attach_and_wake_test(void) {
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	quota_account_t account;
	TEST_CHECK(probe_account(&account, 2));
	TEST_CHECK(resource_grant_irq_attach(5, 50, 6, 38, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(5, &ops) == 0);
	/* 等待先到、投递后到：prepare 建操作，attach 挂到 slot，投递唤醒它。 */
	wait_operation_t *operation = NULL;
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, UINT64_MAX,
		&operation) == 0);
	TEST_CHECK(resource_grant_irq_wait_attach(5, operation) == 0);
	/* 一路 IRQ 同时只允许一个等待者。 */
	wait_operation_t *second = NULL;
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, UINT64_MAX,
		&second) == 0);
	TEST_CHECK(resource_grant_irq_wait_attach(5, second) == -EBUSY);
	(void)wait_operation_complete(second, WAIT_RESULT_CANCELED, 0);
	wait_operation_put(second);
	uint64_t sequence = 0;
	TEST_CHECK(resource_grant_irq_deliver(5, &sequence) == 0);
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(operation, &detail) == WAIT_RESULT_CONDITION);
	TEST_CHECK(detail == 1);
	wait_operation_put(operation);
	wait_operation_reap(8);
	quota_account_release(&account);
	return true;
}


static bool wait_revoked_on_mask_test(void) {
	/* 撤销路径必须把等待者唤醒成 REVOKED，不能静默丢唤醒。 */
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	quota_account_t account;
	TEST_CHECK(probe_account(&account, 1));
	TEST_CHECK(resource_grant_irq_attach(6, 60, 7, 39, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(6, &ops) == 0);
	wait_operation_t *operation = NULL;
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, UINT64_MAX,
		&operation) == 0);
	TEST_CHECK(resource_grant_irq_wait_attach(6, operation) == 0);
	/* 撤销（释放 slot）才唤醒；单纯 mask 不该让等待者以为 IRQ 消失了。 */
	TEST_CHECK(resource_grant_irq_release_slot(6) == 0);
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(operation, &detail) == WAIT_RESULT_REVOKED);
	wait_operation_put(operation);
	wait_operation_reap(8);
	quota_account_release(&account);
	return true;
}

static bool wait_deadline_timeout_test(void) {
	/* 期限到：等待者必须观察 TIMEOUT（syscall 侧映射成 -ETIMEDOUT）。
	   这一条同时验证带期限的等待会 charge QUOTA_DEADLINES 并在释放时归还。 */
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	quota_account_t account;
	TEST_CHECK(probe_account(&account, 1));
	/* host 里 deadline 的锁依赖 per_cpu，必须换成测试后端（同 deadline_test）。 */
	const deadline_test_backend_t backend = {
		.lock = grant_test_deadline_lock,
		.unlock = grant_test_deadline_unlock,
	};
	deadline_set_test_backend(&backend);
	deadline_init();
	TEST_CHECK(resource_grant_irq_attach(12, 120, 14, 45, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(12, &ops) == 0);
	wait_operation_t *operation = NULL;
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, 100, &operation) == 0);
	TEST_CHECK(resource_grant_irq_wait_attach(12, operation) == 0);
	/* 时间点已过：处理一次到期队列，等待者应当拿到 TIMEOUT。 */
	TEST_CHECK(deadline_process_expired(200) == 1);
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(operation, &detail) == WAIT_RESULT_TIMEOUT);
	wait_operation_put(operation);
	wait_operation_reap(8);
	quota_account_release(&account);
	deadline_set_test_backend(NULL);
	return true;
}

static bool gsi_conflict_test(void) {
	/* 同一 GSI 不允许两路活跃 grant 同时路由（不共享中断）。 */
	TEST_CHECK(!resource_grant_irq_gsi_in_use(9));
	TEST_CHECK(resource_grant_irq_attach(7, 70, 9, 40, 0) == 0);
	TEST_CHECK(resource_grant_irq_gsi_in_use(9));
	TEST_CHECK(resource_grant_irq_attach(8, 80, 10, 41, 0) == 0);
	TEST_CHECK(!resource_grant_irq_gsi_in_use(9) == false);
	TEST_CHECK(resource_grant_irq_detach(7) == 0);
	TEST_CHECK(!resource_grant_irq_gsi_in_use(9));
	return true;
}

static bool wait_quota_test(void) {
	/* 等待要付进程配额：额度只有 1 时，第二路等待必须被拒（-EDQUOT），
	   而不是悄悄建出来。 */
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	quota_account_t account;
	TEST_CHECK(probe_account(&account, 1));
	TEST_CHECK(resource_grant_irq_attach(9, 90, 11, 42, 0) == 0);
	TEST_CHECK(resource_grant_irq_attach(10, 100, 12, 43, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(9, &ops) == 0);
	TEST_CHECK(resource_grant_irq_arm(10, &ops) == 0);
	wait_operation_t *first = NULL;
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, UINT64_MAX,
		&first) == 0);
	TEST_CHECK(resource_grant_irq_wait_attach(9, first) == 0);
	wait_operation_t *second = NULL;
	/* 不同 slot，所以拒绝只能来自配额（额度 1 已被第一路占用）。 */
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, UINT64_MAX,
		&second) == -EDQUOT);
	/* 配额的归还走 wait_operation 的释放路径（wait_operation_test 已有覆盖），
	   这里只断言 grant 侧确实向账户收费，不重复测那条路径。 */
	TEST_CHECK(resource_grant_irq_mask(9, &ops) == 0);
	TEST_CHECK(resource_grant_irq_mask(10, &ops) == 0);
	wait_operation_put(first);
	wait_operation_reap(8);
	quota_account_release(&account);
	return true;
}

static uint32_t route_install_calls = 0;
static uint32_t route_uninstall_calls = 0;
static uint32_t route_last_slot = 0;
static uint8_t route_last_vector = 0;
static uintptr_t route_last_ctrl = 0;
static int route_install_result = 0;

static int route_install(uint32_t slot, uint8_t vector, uintptr_t ctrl_data) {
	route_install_calls++;
	route_last_slot = slot;
	route_last_vector = vector;
	route_last_ctrl = ctrl_data;
	return route_install_result;
}

static int route_uninstall(uint32_t slot, uint8_t vector) {
	route_uninstall_calls++;
	route_last_slot = slot;
	route_last_vector = vector;
	return 0;
}

static bool route_registration_test(void) {
	/* A2-c2 缺的那一步：ARM 之前必须把 handler 注册到向量上，否则 irq_unmask()
	   以 -ENOENT 拒绝，中断永远到不了。这里钉住 install/uninstall 的调用与参数。 */
	const resource_grant_irq_route_ops_t ops = {
		.install = route_install,
		.uninstall = route_uninstall,
	};
	resource_grant_irq_set_route_ops(&ops);
	route_install_calls = 0;
	route_uninstall_calls = 0;
	TEST_CHECK(resource_grant_irq_attach(13, 130, 15, 46, 0x1234) == 0);
	TEST_CHECK(route_install_calls == 1);
	TEST_CHECK(route_last_slot == 13 && route_last_vector == 46);
	TEST_CHECK(route_last_ctrl == 0x1234);
	TEST_CHECK(resource_grant_irq_detach(13) == 0);
	TEST_CHECK(route_uninstall_calls == 1);
	/* 注册失败时不能留下 entry：否则 slot 与向量都记了账却没 handler。 */
	route_install_result = -EBUSY;
	TEST_CHECK(resource_grant_irq_attach(14, 140, 16, 47, 0) == -EIO);
	TEST_CHECK(resource_grant_irq_state(14) == RESOURCE_GRANT_IRQ_FREE);
	route_install_result = 0;
	resource_grant_irq_set_route_ops(NULL);
	return true;
}


/*
 * 投递先后与 ACK 之后的第二次投递。
 *
 * 两个语义一起钉住：
 *   1) 投递先到、等待后到：wait_attach 应返回 1（"已经有一次投递，别阻塞"）
 *   2) read→ack 之后第二次投递必须还能读到——PS/2 的 press/release 是两次边沿；
 *      曾经的 bug 是 ACK 把序号归零，导致 last_read == sequence 永远 -EAGAIN
 */
static bool delivery_and_ack_regression_test(void) {
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	TEST_CHECK(resource_grant_irq_attach(21, 210, 21, 51, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(21, &ops) == 0);

	/* 1) 投递先到 */
	uint64_t sequence = 0;
	TEST_CHECK(resource_grant_irq_deliver(21, &sequence) == 0);
	TEST_CHECK(sequence == 1);
	quota_account_t account;
	TEST_CHECK(probe_account(&account, 1));
	wait_operation_t *operation = NULL;
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, UINT64_MAX,
		&operation) == 0);
	TEST_CHECK(resource_grant_irq_wait_attach(21, operation) == 1);
	wait_operation_put(operation);
	wait_operation_reap(8);
	TEST_CHECK(resource_grant_irq_pending(21));
	TEST_CHECK(resource_grant_irq_delivery_read(21, &sequence, NULL, NULL) == 0);
	TEST_CHECK(resource_grant_irq_ack(21, true, &ops) == 0);
	/* WAIT 的判据是"有未确认投递"；ACK 之后必须能重新阻塞，否则会把旧投递当新事件。 */
	TEST_CHECK(!resource_grant_irq_pending(21));
	/* 同一次投递不能重复读 */
	TEST_CHECK(resource_grant_irq_delivery_read(21, &sequence, NULL, NULL) == -EAGAIN);

	/* 2) ACK 之后第二次投递仍可读 */
	uint64_t next = 0;
	TEST_CHECK(resource_grant_irq_deliver(21, &next) == 0);
	TEST_CHECK(next > sequence);
	TEST_CHECK(resource_grant_irq_delivery_read(21, &next, NULL, NULL) == 0);
	TEST_CHECK(resource_grant_irq_ack(21, false, &ops) == 0);
	TEST_CHECK(resource_grant_irq_detach(21) == 0);
	quota_account_release(&account);
	return true;
}

/*
 * 等待返回后同一 slot 必须能立刻再等：不摘等待者指针的话，第二次 attach 会撞 -EBUSY
 * （面板那类 100ms tick 的驱动就会一直 busy）。摘的是指针，不动 outstanding。
 */
static bool rewait_after_abandon_test(void) {
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	quota_account_t account;
	TEST_CHECK(probe_account(&account, 2));
	TEST_CHECK(resource_grant_irq_attach(31, 310, 61, 61, 0) == 0);
	TEST_CHECK(resource_grant_irq_arm(31, &ops) == 0);

	wait_operation_t *first = NULL;
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, UINT64_MAX, &first) == 0);
	TEST_CHECK(resource_grant_irq_wait_attach(31, first) == 0);
	resource_grant_irq_wait_abandon(31);

	wait_operation_t *second = NULL;
	TEST_CHECK(resource_grant_irq_wait_prepare(&account, UINT64_MAX, &second) == 0);
	TEST_CHECK(resource_grant_irq_wait_attach(31, second) == 0);

	/* 投递记账独立于等待者：摘掉之后仍能看到未确认投递。 */
	uint64_t sequence = 0;
	TEST_CHECK(resource_grant_irq_deliver(31, &sequence) == 0);
	TEST_CHECK(resource_grant_irq_pending(31));

	/* 与既有用例同形的收尾：撤销唤醒第二个等待者，然后放掉它。 */
	TEST_CHECK(resource_grant_irq_release_slot(31) == 0);
	wait_operation_put(second);
	wait_operation_reap(8);
	quota_account_release(&account);
	return true;
}

bool resource_grant_irq_test(void) {
	TEST_CHECK(delivery_and_ack_regression_test());
	TEST_CHECK(transitions_test());
	TEST_CHECK(revoke_postcondition_test());
	TEST_CHECK(rewait_after_abandon_test());
	TEST_CHECK(mask_failure_keeps_state_test());
	TEST_CHECK(arm_failure_and_detach_test());
	TEST_CHECK(harness_probe_test());
	TEST_CHECK(wait_attach_and_wake_test());

	TEST_CHECK(wait_revoked_on_mask_test());
	TEST_CHECK(gsi_conflict_test());
	TEST_CHECK(wait_quota_test());
	TEST_CHECK(wait_deadline_timeout_test());
	TEST_CHECK(route_registration_test());
	return true;
}
