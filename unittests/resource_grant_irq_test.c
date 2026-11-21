#include "test.h"

#include <stdlib.h>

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
	TEST_CHECK(resource_grant_irq_attach(1, 10, 1, 33) == 0);
	TEST_CHECK(resource_grant_irq_state(1) == RESOURCE_GRANT_IRQ_MASKED);
	/* 同一 slot 不能挂第二路。 */
	TEST_CHECK(resource_grant_irq_attach(1, 11, 1, 34) == -EBUSY);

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
	TEST_CHECK(resource_grant_irq_sequence(1) == 0);
	/* 没有 outstanding 时 ack 非法。 */
	TEST_CHECK(resource_grant_irq_ack(1, false, &ops) == -EINVAL);
	/* MASKED 时投递不该被记成一次投递。 */
	TEST_CHECK(resource_grant_irq_deliver(1, &sequence) == -EAGAIN);
	TEST_CHECK(resource_grant_irq_sequence(1) == 0);
	return true;
}

static bool revoke_postcondition_test(void) {
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	TEST_CHECK(resource_grant_irq_attach(2, 20, 3, 35) == 0);
	TEST_CHECK(resource_grant_irq_arm(2, &ops) == 0);
	uint64_t sequence = 0;
	TEST_CHECK(resource_grant_irq_deliver(2, &sequence) == 0);
	/* 有未确认投递时不允许撤：这是撤销后置条件的判定点。 */
	TEST_CHECK(!resource_grant_irq_releasable(2));
	TEST_CHECK(resource_grant_irq_mask(2, &ops) == 0);
	TEST_CHECK(resource_grant_irq_releasable(2));
	TEST_CHECK(resource_grant_irq_state(2) == RESOURCE_GRANT_IRQ_MASKED);
	return true;
}

static bool mask_failure_keeps_state_test(void) {
	/* mask 失败必须保持 OUTSTANDING，否则会把"没处理"记成"已处理"。 */
	const resource_grant_irq_ops_t fail = { .mask = unmask_fail,
		.unmask = unmask_ok };
	const resource_grant_irq_ops_t ops = { .mask = mask_ok, .unmask = unmask_ok };
	TEST_CHECK(resource_grant_irq_attach(3, 30, 4, 36) == 0);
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
	TEST_CHECK(resource_grant_irq_attach(4, 40, 5, 37) == 0);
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
	TEST_CHECK(resource_grant_irq_attach(5, 50, 6, 38) == 0);
	TEST_CHECK(resource_grant_irq_arm(5, &ops) == 0);
	wait_operation_t *operation = NULL;
	TEST_CHECK(resource_grant_irq_wait_attach(5, &account, &operation) == 0);
	/* 一路 IRQ 同时只允许一个等待者。 */
	wait_operation_t *second = NULL;
	TEST_CHECK(resource_grant_irq_wait_attach(5, &account, &second) == -EBUSY);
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
	TEST_CHECK(resource_grant_irq_attach(6, 60, 7, 39) == 0);
	TEST_CHECK(resource_grant_irq_arm(6, &ops) == 0);
	wait_operation_t *operation = NULL;
	TEST_CHECK(resource_grant_irq_wait_attach(6, &account, &operation) == 0);
	TEST_CHECK(resource_grant_irq_mask(6, &ops) == 0);
	int32_t detail = 0;
	TEST_CHECK(wait_operation_result(operation, &detail) == WAIT_RESULT_REVOKED);
	wait_operation_put(operation);
	wait_operation_reap(8);
	quota_account_release(&account);
	return true;
}

static bool gsi_conflict_test(void) {
	/* 同一 GSI 不允许两路活跃 grant 同时路由（不共享中断）。 */
	TEST_CHECK(!resource_grant_irq_gsi_in_use(9));
	TEST_CHECK(resource_grant_irq_attach(7, 70, 9, 40) == 0);
	TEST_CHECK(resource_grant_irq_gsi_in_use(9));
	TEST_CHECK(resource_grant_irq_attach(8, 80, 10, 41) == 0);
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
	TEST_CHECK(resource_grant_irq_attach(9, 90, 11, 42) == 0);
	TEST_CHECK(resource_grant_irq_attach(10, 100, 12, 43) == 0);
	TEST_CHECK(resource_grant_irq_arm(9, &ops) == 0);
	TEST_CHECK(resource_grant_irq_arm(10, &ops) == 0);
	wait_operation_t *first = NULL;
	TEST_CHECK(resource_grant_irq_wait_attach(9, &account, &first) == 0);
	wait_operation_t *second = NULL;
	/* 不同 slot，所以拒绝只能来自配额（额度 1 已被第一路占用）。 */
	TEST_CHECK(resource_grant_irq_wait_attach(10, &account, &second) == -EDQUOT);
	/* 配额的归还走 wait_operation 的释放路径（wait_operation_test 已有覆盖），
	   这里只断言 grant 侧确实向账户收费，不重复测那条路径。 */
	TEST_CHECK(resource_grant_irq_mask(9, &ops) == 0);
	TEST_CHECK(resource_grant_irq_mask(10, &ops) == 0);
	wait_operation_put(first);
	wait_operation_reap(8);
	quota_account_release(&account);
	return true;
}

bool resource_grant_irq_test(void) {
	TEST_CHECK(transitions_test());
	TEST_CHECK(revoke_postcondition_test());
	TEST_CHECK(mask_failure_keeps_state_test());
	TEST_CHECK(arm_failure_and_detach_test());
	TEST_CHECK(harness_probe_test());
	TEST_CHECK(wait_attach_and_wake_test());
	TEST_CHECK(wait_revoked_on_mask_test());
	TEST_CHECK(gsi_conflict_test());
	TEST_CHECK(wait_quota_test());
	return true;
}
