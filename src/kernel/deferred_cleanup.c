#include <kernel/deferred_cleanup.h>

#include <kernel/cpu.h>
#include <kernel/device_claim_authority.h>
#include <kernel/kobject.h>
#include <kernel/process.h>
#include <kernel/regression_hook.h>
#include <kernel/sched.h>
#include <kernel/wait_operation.h>
#include <utils/atomic.h>

static volatile uintptr_t reaper_owner;

void kernel_reap_deferred(size_t per_domain_budget) {
	uintptr_t owner = (uintptr_t)per_cpu;
	uintptr_t expected = 0;
	bool outer = false;
	while(!atomic_compare_exchange_weak(&reaper_owner, &expected, owner,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
		if(expected == owner) break;
		expected = 0;
		asm volatile("pause");
	}
	if(expected == 0) outer = true;
	sched_reap_threads(per_domain_budget);
	wait_operation_reap(per_domain_budget);
	process_reap(per_domain_budget);
	regression_reap(per_domain_budget);
	device_claim_authority_reap(per_domain_budget);
	kobject_reap(per_domain_budget);
	if(outer) atomic_store(&reaper_owner, 0, ATOMIC_RELEASE);
}
