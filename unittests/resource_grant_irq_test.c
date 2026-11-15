#include "test.h"

#include <kernel/resource_grant_irq.h>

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

bool resource_grant_irq_test(void) {
	TEST_CHECK(transitions_test());
	TEST_CHECK(revoke_postcondition_test());
	TEST_CHECK(mask_failure_keeps_state_test());
	TEST_CHECK(arm_failure_and_detach_test());
	return true;
}
