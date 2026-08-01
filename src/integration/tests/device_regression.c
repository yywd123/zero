#include "integration_test_cases.h"
#include "integration_test_platform.h"
#include "../integration_test_hooks.h"

#if ZERO_DEVICE_V1_REGRESSION

#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/physical_resource_registry.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/synthetic_device.h>
#include <kernel/wait_token.h>
#include <mm/buddy.h>
#include <mm/memory_object.h>
#include <utils/debug.h>
#include <utils/memutils.h>

#include <limits.h>

incbin_extern(ring3_phase5_synthetic);
incbin_extern(ring3_spin);
incbin_extern(ring3_synthetic_wait);

static volatile uint32_t synthetic_accept_interleave_mode;
static volatile int32_t synthetic_accept_interleave_close;

void integration_test_device_regression_synthetic_accept(process_t *process,
		uint64_t proposal_handle, bool consumed) {
	uint32_t mode = atomic_load(&synthetic_accept_interleave_mode,
		ATOMIC_ACQUIRE);
	if(mode == 0 || (mode == 1 && consumed) || (mode == 2 && !consumed)) return;
	int close_result = capability_close(&process->capabilities, proposal_handle);
	atomic_store(&synthetic_accept_interleave_close, close_result,
		ATOMIC_RELEASE);
}

static int64_t test_phase5_userspace_synthetic(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *manager;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_phase5_synthetic, incbin_sizeof(ring3_phase5_synthetic), &manager);
	volatile uint64_t *control;
	memory_object_t *control_object = integration_test_platform_map_control_page(
		manager, &control);
	cap_handle_t control_handle;
	cap_handle_t manager_handle;
	cap_handle_t process_self;
	if(capability_install(&manager->capabilities, &control_object->object,
			CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, CAP_ENTRY_REVOCABLE,
			&control_handle) != 0 || control_handle != cap_handle_make(2, 1)
			|| device_authority_manager_install(manager, &manager_handle) != 0
			|| manager_handle != cap_handle_make(3, 1)
			|| capability_install(&manager->capabilities, &manager->object,
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
					| CAP_RIGHT_CLOSE,
				CAP_ENTRY_REVOCABLE, &process_self) != 0
			|| process_self != cap_handle_make(4, 1))
		panic("test: phase5 userspace capability setup failed");
	if(thread_start(thread) != 0) panic("test: phase5 userspace start failed");
	kobject_put(&thread->object);
	int64_t status = integration_test_platform_wait_process_death(manager);
	if(status == -EAGAIN && control[4]) {
		process_t *child = NULL;
		if(process_capability_lookup_inspect(manager, control[4],
				ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT,
				&child) == 0) {
			printk("test: phase5 child state=%u as=%u threads=%u live=%u "
				"waiters=%u lifetime={subscribers=%u sealed=%u published=%u} "
				"identity=%lu handle=%lx generation=%lu\n",
				process_state_load(child),
				address_space_state_load(&child->address_space),
				atomic_load(&child->thread_count, ATOMIC_ACQUIRE),
				atomic_load(&child->live_thread_count, ATOMIC_ACQUIRE),
				child->waiter_count, child->lifetime_anchor.subscriber_count,
				child->lifetime_anchor.sealed, child->lifetime_anchor.published,
				child->address_space.identity, control[4], control[3]);
			synthetic_device_dump_process_claims(child);
			kobject_put(&child->object);
		}
	}
	if(status != 0 || control[0] != 1)
		panic("test: phase5 userspace lifecycle failed status=%ld control=%lu stage=%lu detail=%lu",
			status, control[0], control[1], control[2]);
	printk("test: phase5 COM2 IRQ3 mediated lifecycle verified\n");
	kobject_put(&manager->object);
	kobject_put(&control_object->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_synthetic_owner_exit(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *owner;
	process_t *installer;
	process_t *replacement;
	if(process_create(&owner) != 0 || process_create(&installer) != 0
			|| process_create(&replacement) != 0)
		panic("test: synthetic owner process setup failed");
	uint64_t now = clocksource_ns();
	device_v1_claim_proposal_t proposal;
	if(device_authority_claim_propose(owner, NULL, 1, now,
			now + INTEGRATION_TEST_WATCHDOG_TIMEOUT, &proposal) != 0)
		panic("test: synthetic owner proposal failed");
	cap_handle_t claim_handle;
	if(device_authority_claim_accept(installer, owner, &proposal, 1, now,
			CAP_RIGHT_SYNTHETIC_CLAIM_ALL, CAP_ENTRY_REVOCABLE,
			&claim_handle) != 0)
		panic("test: synthetic owner accept failed");
	if(!process_begin_exit(owner, 0) || process_finalize_if_quiescent(owner) != 0)
		panic("test: synthetic owner exit failed");
	now = clocksource_ns();
	if(device_authority_claim_propose(replacement, NULL, 1, now,
			now + INTEGRATION_TEST_WATCHDOG_TIMEOUT, &proposal) != 0)
		panic("test: synthetic owner death did not release claim");
	if(!process_begin_exit(installer, 0)
			|| process_finalize_if_quiescent(installer) != 0
			|| !process_begin_exit(replacement, 0)
			|| process_finalize_if_quiescent(replacement) != 0)
		panic("test: synthetic owner cleanup failed");
	(void)claim_handle;
	kobject_put(&owner->object);
	kobject_put(&installer->object);
	kobject_put(&replacement->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_synthetic_proposal_close_accept(void) {
	uint64_t baseline = buddy_allocated_pages();
	for(uint32_t mode = 1; mode <= 2; mode++) {
		process_t *manager;
		process_t *owner;
		if(process_create(&manager) != 0 || process_create(&owner) != 0)
			panic("test: synthetic proposal race process setup failed");
		cap_handle_t manager_handle;
		cap_handle_t owner_handle;
		if(device_authority_manager_install(manager, &manager_handle) != 0
				|| capability_install(&manager->capabilities, &owner->object,
					ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
						| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
						| CAP_RIGHT_CLOSE, 0, &owner_handle) != 0)
			panic("test: synthetic proposal race authority setup failed");
		cap_handle_t proposal_handle;
		if(synthetic_device_test_proposal_install(manager, manager_handle, owner,
				UINT64_MAX, &proposal_handle) != 0)
			panic("test: synthetic proposal race proposal setup failed");
		syscall_synthetic_device_accept_descriptor_t descriptor = {
			.size = SYSCALL_SYNTHETIC_DEVICE_ACCEPT_DESCRIPTOR_V1_SIZE,
			.version = SYSCALL_ABI_VERSION,
			.owner_process = owner_handle,
			.rights = CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
			.capability_flags = CAP_ENTRY_REVOCABLE,
			.proposal_handle = proposal_handle,
		};
		atomic_store(&synthetic_accept_interleave_mode, mode, ATOMIC_RELEASE);
		atomic_store(&synthetic_accept_interleave_close, INT32_MIN, ATOMIC_RELEASE);
		int64_t accepted = synthetic_device_test_accept_descriptor(manager,
			manager_handle, &descriptor);
		int close_result = atomic_load(&synthetic_accept_interleave_close,
			ATOMIC_ACQUIRE);
		if(mode == 1) {
			if(close_result != 0 || accepted >= 0)
				panic("test: close-first proposal race published claim");
			if(synthetic_device_test_proposal_install(manager, manager_handle, owner,
					UINT64_MAX, &proposal_handle) != 0)
				panic("test: close-first proposal race left hidden claim");
			descriptor.proposal_handle = proposal_handle;
			atomic_store(&synthetic_accept_interleave_mode, 0, ATOMIC_RELEASE);
			accepted = synthetic_device_test_accept_descriptor(manager,
				manager_handle, &descriptor);
			if(accepted <= 0)
				panic("test: close-first proposal retry failed status=%ld", accepted);
		} else if(close_result != -EBADF || accepted <= 0) {
			panic("test: consume-first proposal race result close=%d accept=%ld",
				close_result, accepted);
		}
		if(capability_close(&manager->capabilities, (cap_handle_t)accepted) != 0)
			panic("test: synthetic proposal race claim close failed");
		atomic_store(&synthetic_accept_interleave_mode, 0, ATOMIC_RELEASE);
		if(!process_begin_exit(owner, 0)
				|| process_finalize_if_quiescent(owner) != 0
				|| !process_begin_exit(manager, 0)
				|| process_finalize_if_quiescent(manager) != 0)
			panic("test: synthetic proposal race process cleanup failed");
		kobject_put(&owner->object);
		kobject_put(&manager->object);
		kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	}
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_synthetic_mmio_revoke_once(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *owner;
	process_t *replacement;
	thread_t *owner_thread = integration_test_platform_create_guest_process_full(
		&__ring3_spin, incbin_sizeof(ring3_spin), &owner, false, NULL, false);
	if(process_create(&replacement) != 0 || thread_start(owner_thread) != 0)
		panic("test: synthetic MMIO process setup failed");
	device_v1_snapshot_t snapshot;
	if(device_authority_snapshot(&snapshot) != 0)
		panic("test: synthetic MMIO snapshot failed");
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resources[0].type == DEVICE_V1_RESOURCE_MMIO)
			device = &snapshot.devices[i];
	if(!device || device->resources[0].base != UINT64_C(0x100000000)
			|| device->resources[0].attributes[0] != MEM_4K
			|| device->resources[0].attributes[1] != PHYSICAL_RESOURCE_CACHE_UC
			|| device->resources[0].flags
				!= (PHYSICAL_RESOURCE_FLAG_TEST_ONLY
					| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE))
		panic("test: synthetic MMIO fixture missing");
	uint64_t now = clocksource_ns();
	device_v1_claim_proposal_t proposal;
	if(device_authority_claim_propose(owner, &device->identity, 1, now,
			now + INTEGRATION_TEST_WATCHDOG_TIMEOUT, &proposal) != 0)
		panic("test: synthetic MMIO proposal failed");
	cap_handle_t claim_handle;
	if(device_authority_claim_accept(owner, owner, &proposal, 1, now,
			CAP_RIGHT_SYNTHETIC_CLAIM_ALL, CAP_ENTRY_REVOCABLE,
			&claim_handle) != 0)
		panic("test: synthetic MMIO accept failed");
	kobject_t *claim_object = NULL;
	if(capability_lookup(&owner->capabilities, claim_handle,
			KOBJECT_TYPE_SYNTHETIC_DEVICE_CLAIM,
			CAP_RIGHT_SYNTHETIC_CLAIM_DERIVE, &claim_object) != 0)
		panic("test: synthetic MMIO claim lookup failed");
	synthetic_device_claim_t *claim = (synthetic_device_claim_t *)claim_object;
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[0].identity,
			.length = MEM_4K,
			.rights = DEVICE_V1_RESOURCE_RIGHT_READ
				| DEVICE_V1_RESOURCE_RIGHT_WRITE,
		},
	};
	cap_handle_t resource_handle;
	if(device_resource_derive(owner, claim, &request,
			CAP_RIGHT_DEVICE_MMIO_RESOURCE_ALL, CAP_ENTRY_REVOCABLE,
			&resource_handle) != 0)
		panic("test: synthetic MMIO resource derive failed");
	kobject_t *resource_object = NULL;
	if(capability_lookup(&owner->capabilities, resource_handle,
			KOBJECT_TYPE_DEVICE_MMIO_RESOURCE, CAP_RIGHT_DEVICE_MMIO_MAP,
			&resource_object) != 0)
		panic("test: synthetic MMIO resource lookup failed");
	cap_handle_t mapping_handle;
	if(device_mmio_map(owner, (synthetic_device_resource_t *)resource_object,
			0, MEM_4K, INTEGRATION_TEST_REMAP_PROBE_VADDR,
			DEVICE_MMIO_PROT_READ | DEVICE_MMIO_PROT_WRITE,
			CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL, 0, &mapping_handle) != 0)
		panic("test: synthetic MMIO map failed");
	pte_t *pte = paging_lookup_pte(owner->address_space.pgd,
		INTEGRATION_TEST_REMAP_PROBE_VADDR);
	if(!pte || !(*pte & PAGE_P) || !(*pte & PAGE_US) || !(*pte & PAGE_RW)
			|| !(*pte & PAGE_NX) || !(*pte & PAGE_CD) || !(*pte & PAGE_WT)
			|| paging_leaf_base(*pte, PTE_SHIFT) != UINT64_C(0x100000000))
		panic("test: synthetic MMIO PTE is not user RW/NX/UC");
	printk("test: synthetic MMIO registry-backed paging-only fixture mapped\n");
	integration_test_device_residency_enter(owner_thread, &owner->address_space);
	uint64_t targets = paging_test_remote_targets();
	uint64_t shootdowns = paging_test_remote_shootdowns();
	if(device_authority_claim_revoke(claim) != 0)
		panic("test: synthetic MMIO revoke failed");
	uint64_t target_delta = paging_test_remote_targets() - targets;
	uint64_t ack_delta = paging_test_remote_shootdowns() - shootdowns;
	integration_test_device_residency_leave();
	if(paging_lookup_pte(owner->address_space.pgd,
			INTEGRATION_TEST_REMAP_PROBE_VADDR)
			&& (*paging_lookup_pte(owner->address_space.pgd,
				INTEGRATION_TEST_REMAP_PROBE_VADDR) & PAGE_P))
		panic("test: synthetic MMIO PTE survived revoke");
	if(target_delta == 0 || ack_delta != target_delta)
		panic("test: synthetic MMIO revoke target/ACK mismatch targets=%lu ack=%lu",
			target_delta, ack_delta);
	printk("test: synthetic MMIO revoke residency cpu=%u thread=%p generation=%lu "
		"targets=%lu ack=%lu\n",
		integration_test_device_residency_cpu(), (void *)owner_thread,
		integration_test_device_residency_generation(), target_delta, ack_delta);
	now = clocksource_ns();
	if(device_authority_claim_propose(replacement, &device->identity, 1, now,
			now + INTEGRATION_TEST_WATCHDOG_TIMEOUT, &proposal) != 0)
		panic("test: synthetic MMIO rebind preceded revoke barrier");
	kobject_put(resource_object);
	kobject_put(claim_object);
	(void)mapping_handle;
	if(thread_terminate(owner_thread) != 0
			|| integration_test_platform_wait_process_death(owner) != 0
			|| !process_begin_exit(replacement, 0)
			|| process_finalize_if_quiescent(replacement) != 0)
		panic("test: synthetic MMIO process cleanup failed");
	kobject_put(&owner_thread->object);
	kobject_put(&owner->object);
	kobject_put(&replacement->object);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	return buddy_allocated_pages() == baseline ? 0 : -ENOMEM;
}

static int64_t test_synthetic_mmio_revoke(void) {
	for(uint32_t repeat = 0; repeat < 2; repeat++) {
		int64_t ret = test_synthetic_mmio_revoke_once();
		if(ret != 0) return ret;
	}
	return 0;
}

static int64_t test_synthetic_wait_thread_death(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *process;
	thread_t *thread = integration_test_platform_create_guest_process_full(
		&__ring3_synthetic_wait, incbin_sizeof(ring3_synthetic_wait), &process,
		false, NULL, false);
	uint64_t now = clocksource_ns();
	device_v1_claim_proposal_t proposal;
	if(device_authority_claim_propose(process, NULL, 1, now,
			now + INTEGRATION_TEST_WATCHDOG_TIMEOUT, &proposal) != 0)
		panic("test: synthetic wait proposal failed");
	cap_handle_t claim_handle;
	if(device_authority_claim_accept(process, process, &proposal, 1, now,
			CAP_RIGHT_SYNTHETIC_CLAIM_ALL, CAP_ENTRY_REVOCABLE,
			&claim_handle) != 0)
		panic("test: synthetic wait accept failed");
	kobject_t *claim_object = NULL;
	if(claim_handle != cap_handle_make(1, 1)
			|| capability_lookup(&process->capabilities, claim_handle,
				KOBJECT_TYPE_SYNTHETIC_DEVICE_CLAIM,
				CAP_RIGHT_SYNTHETIC_CLAIM_DERIVE, &claim_object) != 0)
		panic("test: synthetic wait claim lookup failed");
	synthetic_device_claim_t *claim = (synthetic_device_claim_t *)claim_object;
	device_v1_resource_authority_t request = {
		.device_identity = proposal.members[0].identity,
		.resource = {
			.identity = UINT64_C(0x53594e5448524553),
			.length = sizeof(uint64_t),
			.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
				| DEVICE_V1_RESOURCE_RIGHT_READ
				| DEVICE_V1_RESOURCE_RIGHT_WRITE,
		},
	};
	cap_handle_t resource_handle;
	if(device_resource_derive(process, claim, &request,
			CAP_RIGHT_SYNTHETIC_DEVICE_ALL, CAP_ENTRY_REVOCABLE,
			&resource_handle) != 0 || resource_handle != cap_handle_make(2, 1))
		panic("test: synthetic wait resource derive failed");
	wait_token_object_t *token;
	if(wait_token_object_create(&token) != 0)
		panic("test: synthetic wait token create failed");
	cap_handle_t token_handle;
	if(capability_install(&process->capabilities, &token->object,
			CAP_RIGHT_WAIT_TOKEN_ALL, CAP_ENTRY_REVOCABLE, &token_handle) != 0
			|| token_handle != cap_handle_make(3, 1))
		panic("test: synthetic wait token install failed");
	kobject_put(claim_object);
	if(thread_start(thread) != 0)
		panic("test: synthetic wait thread start failed");
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(thread_state_load(thread) != THREAD_BLOCKED
			&& clocksource_ns() < deadline) asm volatile("hlt");
	if(thread_state_load(thread) != THREAD_BLOCKED)
		panic("test: synthetic wait thread did not block thread=%u process=%u "
			"status=%ld reason=%u", thread_state_load(thread),
			process_state_load(process), process->exit_record.status,
			process->exit_record.reason);
	if(thread_terminate(thread) != 0)
		panic("test: synthetic wait thread terminate failed");
	int64_t status = integration_test_platform_wait_process_death(process);
	if(status != 0 || wait_token_object_cancel(token) != 0)
		panic("test: synthetic wait death cleanup failed status=%ld", status);
	if(wait_token_object_close(token) != 0)
		panic("test: synthetic wait token close failed");
	kobject_put(&thread->object);
	kobject_put(&process->object);
	return integration_test_platform_drain_reclaim(baseline) ? 0 : -ENOMEM;
}

int64_t integration_test_case_phase5_synthetic(void) {
	return test_phase5_userspace_synthetic();
}

int64_t integration_test_case_synthetic_owner_exit(void) {
	return test_synthetic_owner_exit();
}

int64_t integration_test_case_synthetic_proposal_race(void) {
	return test_synthetic_proposal_close_accept();
}

int64_t integration_test_case_synthetic_mmio_revoke(void) {
	return test_synthetic_mmio_revoke();
}

int64_t integration_test_case_synthetic_wait_death(void) {
	return test_synthetic_wait_thread_death();
}

static const integration_test_case_t tests[] = {
	/* "phase5_synthetic" */
	/* "synthetic_owner_exit" */
	/* "synthetic_proposal_race" */
	/* "synthetic_mmio_revoke" */
	/* "synthetic_wait_death" */
	{ "phase5_synthetic", integration_test_case_phase5_synthetic, 2 },
	{ "synthetic_owner_exit", integration_test_case_synthetic_owner_exit, 1 },
	{ "synthetic_proposal_race", integration_test_case_synthetic_proposal_race, 1 },
	{ "synthetic_mmio_revoke", integration_test_case_synthetic_mmio_revoke, 2 },
	{ "synthetic_wait_death", integration_test_case_synthetic_wait_death, 1 },
};

const integration_test_suite_t integration_test_device_regression_suite = {
	.name = "device_regression",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};

#endif
