/*
 * owner-death 的 lifetime 债务：进程退出时若有订阅者报 LIFETIME_DEATH_CLEANUP_DEBT，
 * finalizer 必须停在 PROCESS_DYING，直到订阅者显式 cleanup_complete；之后重试并到 DEAD。
 *
 * 这条用例原先寄居在 device.c（和设备 claim 无关，只是当年一起写的），
 * device claim lane 退役后搬到这里，保留原来的断言与页基线判据。
 */
#include <integration/framework.h>
#include <integration/platform.h>

#include <kernel/kobject.h>
#include <kernel/lifetime_anchor.h>
#include <kernel/panic.h>
#include <kernel/process.h>
#include <mm/buddy.h>

typedef struct lifetime_debt_probe {
	kobject_t object;
	lifetime_subscription_t subscription;
	bool released;
} lifetime_debt_probe_t;

static void lifetime_debt_probe_release(kobject_t *base) {
	lifetime_debt_probe_t *probe = container_of(base, lifetime_debt_probe_t,
		object);
	lifetime_subscription_unbind(&probe->subscription);
	probe->released = true;
}

static lifetime_death_result_t lifetime_debt_probe_callback(
		kobject_t *subscriber, void *context) {
	(void)subscriber;
	(void)context;
	return LIFETIME_DEATH_CLEANUP_DEBT;
}

static int64_t test_lifetime_debt_finalizer(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *owner;
	if(process_create(&owner) != 0) panic("test: lifetime debt owner setup failed");
	lifetime_debt_probe_t probe = {0};
	kobject_init(&probe.object, KOBJECT_TYPE_ENDPOINT,
		lifetime_debt_probe_release);
	lifetime_subscription_init(&probe.subscription);
	if(lifetime_anchor_bind(&owner->lifetime_anchor, &probe.subscription,
			&probe.object, lifetime_debt_probe_callback, NULL) != 0)
		panic("test: lifetime debt bind failed");
	if(!process_begin_exit(owner, 0)
			|| process_finalize_if_quiescent(owner) != -EBUSY
			|| process_state_load(owner) != PROCESS_DYING)
		panic("test: lifetime debt did not gate finalizer");
	lifetime_subscription_cleanup_complete(&probe.subscription);
	if(integration_test_platform_wait_process_death(owner) != 0)
		panic("test: lifetime debt did not retry process finalizer");
	kobject_put(&probe.object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	if(!probe.released) panic("test: lifetime debt probe reference leaked");
	kobject_put(&owner->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static const integration_test_case_t tests[] = {
	{ "lifetime_debt_finalizer", test_lifetime_debt_finalizer, 1 },
};

const integration_test_suite_t integration_test_lifetime_suite = {
	.name = "lifetime",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
