#include "integration_test_framework.h"
#include "integration_test_platform.h"

#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/endpoint.h>
#include <kernel/endpoint_capability.h>
#include <kernel/process.h>
#include <kernel/sched.h>

#include <mm/buddy.h>
#include <mm/memory_object.h>

#include <utils/debug.h>

incbin_extern(ring3_registry_broker);

static void wait_control(process_t *broker, volatile uint64_t *control,
		size_t word, uint64_t value) {
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(control[word] != value && clocksource_ns() < deadline) {
		kernel_reap_deferred(INTEGRATION_TEST_REAPER_BUDGET);
		if(process_state_load(broker) == PROCESS_DEAD)
			panic("test: phase4 userspace exited status=%ld reason=%u control=%lu "
				"fault=%lx ip=%lx", broker->exit_record.status,
				broker->exit_record.reason, control[word],
				broker->exit_record.fault_address,
				broker->exit_record.fault_instruction_pointer);
		asm volatile("hlt");
	}
	if(control[word] != value)
		panic("test: phase4 userspace control timeout word=%zu got=%lu",
			word, control[word]);
}

static endpoint_t *lookup_endpoint(process_t *broker, cap_handle_t handle) {
	kobject_t *object = NULL;
	if(capability_lookup_inspect(&broker->capabilities, handle,
			KOBJECT_TYPE_ENDPOINT, ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT,
			&object) != 0)
		panic("test: phase4 userspace endpoint lookup failed handle=%lx", handle);
	return endpoint_from_kobject(object);
}

static int64_t test_phase4_userspace_registry(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *broker;
	thread_t *broker_thread = integration_test_platform_create_guest_process(
		&__ring3_registry_broker, incbin_sizeof(ring3_registry_broker), &broker);
	volatile uint64_t *control;
	memory_object_t *control_object
		= integration_test_platform_map_control_page(broker, &control);
	cap_handle_t control_handle;
	if(capability_install(&broker->capabilities, &control_object->object,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_REVOKE
				| CAP_RIGHT_CLOSE,
			CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE, &control_handle) != 0
			|| control_handle != cap_handle_make(2, 1))
		panic("test: phase4 control capability install failed");
	if(thread_start(broker_thread) != 0)
		panic("test: phase4 userspace start failed");
	wait_control(broker, control, 0, 2);
	endpoint_t *old_listener = lookup_endpoint(broker, control[1]);
	endpoint_t *old_lease = lookup_endpoint(broker, control[2]);
	control[61] = 1;
	wait_control(broker, control, 0, 3);
	endpoint_t *new_listener = lookup_endpoint(broker, control[3]);
	endpoint_t *new_lease = lookup_endpoint(broker, control[6]);
	endpoint_t *accounting_probe = lookup_endpoint(broker, control[10]);
	control[62] = 1;
	wait_control(broker, control, 0, 1);
	if(control[15] != 0 || control[7] != 2 || control[8] != 2
			|| control[11] == 0 || control[11] != control[12]
			|| control[11] == control[13]
			|| (control[11] & (MEM_4K - 1)) != 0
			|| (control[13] & (MEM_4K - 1)) != 0)
		panic("test: phase4 userspace policy result invalid");
	endpoint_inspect_t inspect;
	if(endpoint_inspect(old_listener, &inspect) != 0
			|| !(inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 old listener remained live");
	if(endpoint_inspect(old_lease, &inspect) != 0
			|| !(inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 old lease remained live");
	if(endpoint_inspect(new_listener, &inspect) != 0
			|| !(inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 restarted listener remained live");
	if(endpoint_inspect(new_lease, &inspect) != 0
			|| !(inspect.state_flags & ENDPOINT_STATE_OWNER_DEATH_TRIGGERED))
		panic("test: phase4 restarted lease remained live");
	if(endpoint_inspect(accounting_probe, &inspect) != 0
			|| inspect.lifecycle != ZERO_EXPERIMENTAL_ENDPOINT_LIFECYCLE_LIVE)
		panic("test: phase4 endpoint accounting probe invalid");
	printk("test: phase4 mechanism observations owner-death=4 accounting=live\n");
	endpoint_put(old_listener);
	endpoint_put(old_lease);
	endpoint_put(new_listener);
	endpoint_put(new_lease);
	endpoint_put(accounting_probe);
	control[63] = 1;
	printk("test: phase4 control-page final PASS\n");
	kobject_put(&broker_thread->object);
	int64_t status = integration_test_platform_wait_process_death(broker);
	kobject_put(&broker->object);
	kobject_put(&control_object->object);
	if(status != 0) return -EINVAL;
	return integration_test_platform_drain_reclaim(baseline) ? 0 : -ENOMEM;
}

static const integration_test_case_t tests[] = {
	{ "phase4_registry", test_phase4_userspace_registry, 2 },
};

const integration_test_suite_t integration_test_registry_suite = {
	.name = "registry",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
