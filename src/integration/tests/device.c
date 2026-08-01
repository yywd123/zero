#include "integration_test_cases.h"
#include "integration_test_platform.h"
#include "../integration_test_hooks.h"

#include "../../arch/x86_64/integration/runner.h"

#include <kernel/address_space_mapping.h>
#include <kernel/apic.h>
#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deferred_cleanup.h>
#include <kernel/device_catalog_bootstrap.h>
#include <kernel/device_claim.h>
#include <kernel/device_claim_authority.h>
#include <kernel/device_discovery_capability.h>
#include <kernel/intr.h>
#include <kernel/io.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <mm/buddy.h>
#include <mm/vmem.h>
#include <utils/debug.h>
#include <utils/memutils.h>

#define TEST_RESIDENCY_BARRIER_VECTOR 0x85

incbin_extern(ring3_spin);

static process_t *active_device_manager;
static cap_handle_t active_device_catalog;
static volatile uint64_t active_device_request_sequence;

static address_space_t *volatile residency_barrier_address_space;
static volatile uint32_t residency_barrier_entered;
static volatile uint32_t residency_barrier_release;
static volatile uint32_t residency_barrier_exited;
static volatile uint32_t residency_barrier_cpu;
static volatile uint32_t residency_barrier_origin_cpu;
static volatile uint32_t residency_barrier_sent;
static volatile uint32_t residency_barrier_completed;
static thread_t *volatile residency_barrier_thread;
static volatile uint64_t residency_barrier_generation;
static volatile uint32_t residency_barrier_reject;
static volatile uint32_t residency_barrier_observed_cpu;
static thread_t *volatile residency_barrier_observed_thread;
static volatile uint64_t residency_barrier_observed_generation;

enum {
	RESIDENCY_REJECT_NONE,
	RESIDENCY_REJECT_INACTIVE,
	RESIDENCY_REJECT_KERNEL_FRAME,
	RESIDENCY_REJECT_CPU,
	RESIDENCY_REJECT_SNAPSHOT,
	RESIDENCY_REJECT_THREAD,
	RESIDENCY_REJECT_GENERATION,
};

static struct intr_regs_frame *residency_barrier_handler(
		struct intr_regs_frame *frame, void *data) {
	(void)data;
	address_space_t *target = atomic_load(&residency_barrier_address_space,
		ATOMIC_ACQUIRE);
	thread_t *expected_thread = atomic_load(&residency_barrier_thread,
		ATOMIC_ACQUIRE);
	uint32_t expected_cpu = atomic_load(&residency_barrier_cpu, ATOMIC_ACQUIRE);
	uint64_t expected_generation = atomic_load(&residency_barrier_generation,
		ATOMIC_ACQUIRE);
	atomic_store(&residency_barrier_observed_cpu, per_cpu->apic_id,
		ATOMIC_RELAXED);
	atomic_store(&residency_barrier_observed_thread,
		atomic_load(&per_cpu->current_thread, ATOMIC_ACQUIRE), ATOMIC_RELAXED);
	atomic_store(&residency_barrier_observed_generation,
		atomic_load(&per_cpu->switch_generation, ATOMIC_ACQUIRE), ATOMIC_RELAXED);
	if(!target || !expected_thread) {
		atomic_store(&residency_barrier_reject, RESIDENCY_REJECT_INACTIVE,
			ATOMIC_RELEASE);
		goto complete;
	}
	if(!interrupt_frame_from_user(frame)) {
		atomic_store(&residency_barrier_reject, RESIDENCY_REJECT_KERNEL_FRAME,
			ATOMIC_RELEASE);
		goto complete;
	}
	if(per_cpu->apic_id != expected_cpu
			|| per_cpu->apic_id == atomic_load(&residency_barrier_origin_cpu,
				ATOMIC_ACQUIRE)) {
		atomic_store(&residency_barrier_reject, RESIDENCY_REJECT_CPU,
			ATOMIC_RELEASE);
		goto complete;
	}
	cpu_address_space_snapshot_t snapshot = cpu_address_space_snapshot_load(
		(cpu_t *)per_cpu);
	if(snapshot.state != CPU_AS_USER
			|| snapshot.active_address_space != target
			|| snapshot.switch_generation != expected_generation) {
		atomic_store(&residency_barrier_reject, RESIDENCY_REJECT_SNAPSHOT,
			ATOMIC_RELEASE);
		goto complete;
	}
	if(atomic_load(&per_cpu->current_thread, ATOMIC_ACQUIRE) != expected_thread) {
		atomic_store(&residency_barrier_reject, RESIDENCY_REJECT_THREAD,
			ATOMIC_RELEASE);
		goto complete;
	}
	if(atomic_load(&per_cpu->switch_generation, ATOMIC_ACQUIRE)
			!= expected_generation || (expected_generation & 1)) {
		atomic_store(&residency_barrier_reject, RESIDENCY_REJECT_GENERATION,
			ATOMIC_RELEASE);
		goto complete;
	}
	uint32_t expected = 0;
	if(!atomic_compare_exchange_strong(&residency_barrier_entered, &expected, 1,
			ATOMIC_ACQ_REL, ATOMIC_RELAXED))
		goto complete;
	atomic_store(&residency_barrier_reject, RESIDENCY_REJECT_NONE,
		ATOMIC_RELEASE);
	while(!atomic_load(&residency_barrier_release, ATOMIC_ACQUIRE)) {
		paging_service_pending_tlb();
		asm volatile("pause");
	}
	atomic_store(&residency_barrier_exited, 1, ATOMIC_RELEASE);

complete:
	return frame;
}

void integration_test_device_interrupt_eoi(uint8_t vector) {
	if(vector == TEST_RESIDENCY_BARRIER_VECTOR)
		atomic_add_fetch(&residency_barrier_completed, 1, ATOMIC_RELEASE);
}

void integration_test_device_residency_enter(thread_t *owner_thread,
		address_space_t *address_space) {
	uint32_t sent = atomic_load(&residency_barrier_sent, ATOMIC_ACQUIRE);
	if(sent != atomic_load(&residency_barrier_completed, ATOMIC_ACQUIRE))
		panic("test: residency barrier stale IPI sent=%u completed=%u", sent,
			atomic_load(&residency_barrier_completed, ATOMIC_RELAXED));
	atomic_store(&residency_barrier_sent, 0, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_completed, 0, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_release, 0, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_exited, 0, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_cpu, THREAD_CPU_NONE, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_generation, 0, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_thread, NULL, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_reject, RESIDENCY_REJECT_NONE,
		ATOMIC_RELAXED);
	atomic_store(&residency_barrier_observed_cpu, THREAD_CPU_NONE,
		ATOMIC_RELAXED);
	atomic_store(&residency_barrier_observed_thread, NULL, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_observed_generation, 0, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_entered, 0, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_origin_cpu, per_cpu->apic_id, ATOMIC_RELAXED);
	atomic_store(&residency_barrier_address_space, address_space, ATOMIC_RELEASE);
	uint32_t target_cpu;
	uint64_t initial_generation;
	int dispatch = qemu_test_sched_dispatch_arm(owner_thread, per_cpu->apic_id,
		&target_cpu, &initial_generation);
	if(dispatch != 0)
		panic("test: residency dispatch arm failed ret=%d owner=%p state=%u cpu=%u",
			dispatch, (void *)owner_thread, thread_state_load(owner_thread),
			atomic_load(&owner_thread->running_cpu, ATOMIC_ACQUIRE));
	cpu_t *cpu = cpu_get_by_apic_id(target_cpu);
	if(!cpu) panic("test: residency dispatch selected missing cpu=%u", target_cpu);
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	uint64_t next_kick = 0;
	while(!atomic_load(&residency_barrier_entered, ATOMIC_ACQUIRE)
			&& clocksource_ns() < deadline) {
		sent = atomic_load(&residency_barrier_sent, ATOMIC_ACQUIRE);
		uint32_t completed = atomic_load(&residency_barrier_completed,
			ATOMIC_ACQUIRE);
		if(sent == completed) {
			uint64_t now = clocksource_ns();
			cpu_address_space_snapshot_t snapshot =
				cpu_address_space_snapshot_load(cpu);
			thread_t *current = atomic_load(&cpu->current_thread, ATOMIC_ACQUIRE);
			uint64_t generation = atomic_load(&cpu->switch_generation,
				ATOMIC_ACQUIRE);
			if(generation != initial_generation && !(generation & 1)
					&& generation == snapshot.switch_generation
					&& snapshot.state == CPU_AS_USER
					&& snapshot.active_address_space == address_space
					&& current == owner_thread) {
				atomic_store(&residency_barrier_cpu, target_cpu, ATOMIC_RELAXED);
				atomic_store(&residency_barrier_generation, generation,
					ATOMIC_RELAXED);
				atomic_store(&residency_barrier_thread, owner_thread, ATOMIC_RELEASE);
				atomic_store(&residency_barrier_sent, sent + 1, ATOMIC_RELEASE);
				apic_ipi_send(target_cpu, IPI_FIXED, TEST_RESIDENCY_BARRIER_VECTOR);
			} else if(now >= next_kick) {
				qemu_test_sched_dispatch_kick(owner_thread, target_cpu);
				next_kick = now + TIME_1MS;
			}
		}
		asm volatile("pause");
	}
	if(!atomic_load(&residency_barrier_entered, ATOMIC_ACQUIRE)) {
		cpu_address_space_snapshot_t snapshot = cpu_address_space_snapshot_load(cpu);
		panic("test: residency rendezvous timeout owner=%p state=%u owner_cpu=%u "
			"origin=%u target=%u initial_gen=%lu target_gen=%lu snapshot_gen=%lu "
			"as_state=%u current=%p sent=%u completed=%u reject=%u "
			"observed_cpu=%u observed_thread=%p observed_gen=%lu",
			(void *)owner_thread, thread_state_load(owner_thread),
			atomic_load(&owner_thread->running_cpu, ATOMIC_ACQUIRE),
			atomic_load(&residency_barrier_origin_cpu, ATOMIC_RELAXED), target_cpu,
			initial_generation,
			atomic_load(&cpu->switch_generation, ATOMIC_ACQUIRE),
			snapshot.switch_generation, snapshot.state,
			(void *)atomic_load(&cpu->current_thread, ATOMIC_ACQUIRE),
			atomic_load(&residency_barrier_sent, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_completed, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_reject, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_observed_cpu, ATOMIC_RELAXED),
			(void *)atomic_load(&residency_barrier_observed_thread, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_observed_generation, ATOMIC_RELAXED));
	}
}

void integration_test_device_residency_leave(void) {
	atomic_store(&residency_barrier_release, 1, ATOMIC_RELEASE);
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while((!atomic_load(&residency_barrier_exited, ATOMIC_ACQUIRE)
			|| atomic_load(&residency_barrier_completed, ATOMIC_ACQUIRE)
				!= atomic_load(&residency_barrier_sent, ATOMIC_ACQUIRE))
			&& clocksource_ns() < deadline)
		asm volatile("pause");
	if(!atomic_load(&residency_barrier_exited, ATOMIC_ACQUIRE)
			|| atomic_load(&residency_barrier_completed, ATOMIC_ACQUIRE)
				!= atomic_load(&residency_barrier_sent, ATOMIC_ACQUIRE))
		panic("test: residency hold did not exit cpu=%u thread=%p generation=%lu "
			"entered=%u exited=%u release=%u sent=%u completed=%u reject=%u",
			atomic_load(&residency_barrier_cpu, ATOMIC_RELAXED),
			(void *)atomic_load(&residency_barrier_thread, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_generation, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_entered, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_exited, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_release, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_sent, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_completed, ATOMIC_RELAXED),
			atomic_load(&residency_barrier_reject, ATOMIC_RELAXED));
	thread_t *owner_thread = atomic_load(&residency_barrier_thread,
		ATOMIC_ACQUIRE);
	uint32_t target_cpu = atomic_load(&residency_barrier_cpu, ATOMIC_ACQUIRE);
	qemu_test_sched_dispatch_disarm(owner_thread, target_cpu);
	atomic_store(&residency_barrier_address_space, NULL, ATOMIC_RELEASE);
	atomic_store(&residency_barrier_thread, NULL, ATOMIC_RELEASE);
}

uint32_t integration_test_device_residency_cpu(void) {
	return atomic_load(&residency_barrier_cpu, ATOMIC_ACQUIRE);
}

uint64_t integration_test_device_residency_generation(void) {
	return atomic_load(&residency_barrier_generation, ATOMIC_ACQUIRE);
}

void integration_test_device_init(void) {
	if(intr_register_handler(TEST_RESIDENCY_BARRIER_VECTOR,
			residency_barrier_handler, NULL) != 0)
		panic("test: failed to register residency barrier vector");
	if(process_create(&active_device_manager) != 0
			|| device_catalog_bootstrap_init(active_device_manager) != 0)
		panic("test: active device catalog bootstrap failed");
	int64_t catalog = device_catalog_bootstrap_open(active_device_manager);
	if(catalog <= 0)
		panic("test: active device catalog open failed status=%ld", catalog);
	active_device_catalog = (cap_handle_t)catalog;
}

typedef struct active_device_view {
	cap_handle_t handle;
	zero_experimental_device_summary_record_t summary;
	zero_experimental_device_view_resource_record_t resources[2];
} active_device_view_t;

typedef struct active_device_claim {
	process_t *target;
	cap_handle_t target_process;
	cap_handle_t view;
	cap_handle_t receipt;
	cap_handle_t control;
	cap_handle_t bundle;
	cap_handle_t pio;
	cap_handle_t irq;
	cap_handle_t mmio;
	zero_experimental_device_identity_t request_identity;
} active_device_claim_t;

typedef struct active_device_vga_profile {
	zero_experimental_device_profile_header_record_t header;
	zero_experimental_device_profile_resource_request_record_t resource;
} active_device_vga_profile_t;

typedef struct active_device_com2_profile {
	zero_experimental_device_profile_header_record_t header;
	zero_experimental_device_profile_resource_request_record_t resources[2];
} active_device_com2_profile_t;

__maybe_unused static bool active_device_identity_equal(
		zero_experimental_device_identity_t a,
		zero_experimental_device_identity_t b) {
	return a.low == b.low && a.high == b.high;
}

static void active_device_copy_record(void *destination, const void *source,
		size_t size) {
	volatile uint8_t *out = destination;
	const uint8_t *in = source;
	for(size_t i = 0; i < size; i++) out[i] = in[i];
}

__maybe_unused static active_device_view_t active_device_find_view(bool vga) {
	cap_handle_t scan;
	if(device_discovery_catalog_capability_scan(active_device_manager,
			active_device_catalog, &scan) != 0)
		panic("test: active device catalog scan failed");
	active_device_view_t found = {0};
	for(uint32_t item = 0; item < 8; item++) {
		cap_handle_t view = CAP_HANDLE_INVALID;
		int ret = device_discovery_scan_capability_next(active_device_manager,
			scan, &view);
		if(ret == ZERO_EXPERIMENTAL_DEVICE_SCAN_END) break;
		if(ret != ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM)
			panic("test: active device scan next failed status=%d", ret);
		active_device_view_t candidate = { .handle = view };
		uint32_t cursor = 0;
		uint16_t resources = 0;
		while(1) {
			alignas(8) uint8_t record[ZERO_EXPERIMENTAL_DEVICE_DISCOVERY_RECORD_SPAN_MAX];
			ret = device_discovery_view_capability_describe(active_device_manager,
				view, cursor, record, sizeof(record), 0);
			if(ret == 0) break;
			if(ret < 0 || (ret & 7))
				panic("test: active device view describe failed status=%d", ret);
			zero_experimental_device_record_header_t *header = (void *)record;
			if(header->type == ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY)
				active_device_copy_record(&candidate.summary, record,
					sizeof(candidate.summary));
			else if(header->type == ZERO_EXPERIMENTAL_DEVICE_RECORD_VIEW_RESOURCE) {
				if(resources == 2) panic("test: active device resource overflow");
				active_device_copy_record(&candidate.resources[resources++], record,
					sizeof(candidate.resources[0]));
			}
			cursor += (uint32_t)ret;
		}
		zero_experimental_device_identity_t expected = vga
			? (zero_experimental_device_identity_t) {
				.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_LOW,
				.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_HIGH,
			} : (zero_experimental_device_identity_t) {
				.low = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_LOW,
				.high = ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_HIGH,
			};
		if(active_device_identity_equal(candidate.summary.class_identity, expected)) {
			if(found.handle) panic("test: duplicate active device fixture");
			found = candidate;
		} else if(capability_close(&active_device_manager->capabilities, view) != 0) {
			panic("test: active device rejected view close");
		}
	}
	if(capability_close(&active_device_manager->capabilities, scan) != 0)
		panic("test: active device scan close failed");
	if(!found.handle)
		panic("test: active device fixture publication missing vga=%u", vga);
	int revalidate = device_discovery_view_capability_revalidate(
		active_device_manager, found.handle);
	if(revalidate != 0)
		panic("test: active device fixture view stale vga=%u status=%d", vga,
			revalidate);
	return found;
}

static void active_device_parse_proposal(cap_handle_t proposal,
		active_device_claim_t *claim, uint16_t expected_resources) {
	kobject_t *base = NULL;
	if(capability_lookup(&active_device_manager->capabilities, proposal,
			KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL,
			ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_DESCRIBE, &base) != 0)
		panic("test: active device proposal lookup failed");
	device_claim_proposal_object_t *object = container_of(base,
		device_claim_proposal_object_t, object);
	uint32_t cursor = 0;
	while(1) {
		alignas(8) uint8_t record[128];
		int ret = device_claim_proposal_describe(object, cursor, record,
			sizeof(record), 0);
		if(ret == 0) break;
		if(ret < 0 || (ret & 7))
			panic("test: active device proposal describe failed status=%d", ret);
		zero_experimental_device_record_header_t *header = (void *)record;
		if(header->type == ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_SUMMARY) {
			zero_experimental_device_proposal_summary_record_t *summary =
				(void *)record;
			if(summary->resource_count != expected_resources
					|| !active_device_identity_equal(summary->request_identity,
						claim->request_identity))
				panic("test: active device proposal summary mismatch");
			claim->receipt = summary->receipt_handle;
		} else if(header->type
				== ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_INSTALL) {
			zero_experimental_device_proposal_install_record_t *install =
				(void *)record;
			switch(install->object_kind) {
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_CLAIM_CONTROL:
					claim->control = install->future_handle; break;
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_RESOURCE_BUNDLE:
					claim->bundle = install->future_handle; break;
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_PIO:
					claim->pio = install->future_handle; break;
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_IRQ:
					claim->irq = install->future_handle; break;
				case ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_MMIO:
					claim->mmio = install->future_handle; break;
			}
		}
		cursor += (uint32_t)ret;
	}
	kobject_put(base);
	if(!claim->receipt || !claim->control || !claim->bundle
			|| (expected_resources == 1 && !claim->mmio)
			|| (expected_resources == 2 && (!claim->pio || !claim->irq)))
		panic("test: active device proposal future handles incomplete");
}

__maybe_unused static active_device_claim_t active_device_claim(bool vga,
		process_t *target,
		active_device_view_t view) {
	active_device_claim_t claim = { .target = target, .view = view.handle };
	uint64_t sequence = atomic_add_fetch(&active_device_request_sequence, 1,
		ATOMIC_RELAXED);
	claim.request_identity = (zero_experimental_device_identity_t) {
		.low = UINT64_C(0x51454d5541435400) | sequence,
		.high = target->address_space.identity ^ UINT64_C(0xa55ac33c5aa53cc3),
	};
	uint64_t process_rights = ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY
		| CAP_RIGHT_CLOSE;
	if(capability_install(&active_device_manager->capabilities, &target->object,
			process_rights, 0, &claim.target_process) != 0)
		panic("test: active device target process install failed");
	cap_handle_t proposal = CAP_HANDLE_INVALID;
	uint64_t expiry = clocksource_ns() + DEVICE_CLAIM_MAX_PROPOSAL_TTL_NS;
	if(vga) {
		active_device_vga_profile_t profile = {
			.header = {
				.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_HEADER,
					.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
					.size = sizeof(profile.header) },
				.request_identity = claim.request_identity,
				.resource_request_count = 1,
				.manager_control_install_tag = 100 + sequence * 10,
				.target_bundle_install_tag = 101 + sequence * 10,
			},
			.resource = {
				.header = {
					.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
					.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
					.size = sizeof(profile.resource),
				},
				.view_resource_key = view.resources[0].resource_key,
				.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO,
				.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
				.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP,
				.requested_length = MEM_4K,
				.type_request_word0 = MEM_4K,
				.type_request_word1 = ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC,
				.output_install_tag = 102 + sequence * 10,
			},
		};
		if(device_claim_capability_propose(active_device_manager,
				active_device_catalog, view.handle, claim.target_process, &profile,
				sizeof(profile), expiry, &proposal) != 0)
			panic("test: active VGA proposal failed");
		active_device_parse_proposal(proposal, &claim, 1);
	} else {
		const zero_experimental_device_view_resource_record_t *pio = NULL;
		const zero_experimental_device_view_resource_record_t *irq = NULL;
		for(uint16_t i = 0; i < 2; i++) {
			if(view.resources[i].resource_type
					== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO) pio = &view.resources[i];
			else if(view.resources[i].resource_type
					== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ) irq = &view.resources[i];
		}
		if(!pio || !irq) panic("test: active COM2 resources missing");
		active_device_com2_profile_t profile = {
			.header = {
				.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_HEADER,
					.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
					.size = sizeof(profile.header) },
				.request_identity = claim.request_identity,
				.resource_request_count = 2,
				.manager_control_install_tag = 100 + sequence * 10,
				.target_bundle_install_tag = 101 + sequence * 10,
			},
		};
		zero_experimental_device_profile_resource_request_record_t pio_request = {
			.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(pio_request) },
			.view_resource_key = pio->resource_key,
			.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO,
			.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
			.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK,
			.requested_length = 8,
			.type_request_word0 = ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_8,
			.output_install_tag = 102 + sequence * 10,
		};
		zero_experimental_device_profile_resource_request_record_t irq_request = {
			.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(irq_request) },
			.view_resource_key = irq->resource_key,
			.expected_resource_type = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ,
			.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
			.requested_operation_rights = ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK,
			.requested_length = 1,
			.type_request_word0 = ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE,
			.output_install_tag = 103 + sequence * 10,
		};
		if(pio_request.view_resource_key < irq_request.view_resource_key) {
			profile.resources[0] = pio_request;
			profile.resources[1] = irq_request;
		} else {
			profile.resources[0] = irq_request;
			profile.resources[1] = pio_request;
		}
		if(device_claim_capability_propose(active_device_manager,
				active_device_catalog, view.handle, claim.target_process, &profile,
				sizeof(profile), expiry, &proposal) != 0)
			panic("test: active COM2 proposal failed");
		active_device_parse_proposal(proposal, &claim, 2);
	}
	if(device_claim_commit_syscall(active_device_manager, proposal) != 0)
		panic("test: active device commit failed");
	return claim;
}

static zero_experimental_device_receipt_status_record_t active_device_status(
		active_device_claim_t *claim) {
	kobject_t *base = NULL;
	if(capability_lookup(&active_device_manager->capabilities, claim->receipt,
			KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT,
			ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE, &base) != 0)
		panic("test: active device receipt lookup failed");
	zero_experimental_device_receipt_status_record_t status;
	if(device_claim_receipt_read(container_of(base,
			device_claim_receipt_object_t, object), &status) != 0)
		panic("test: active device receipt read failed");
	kobject_put(base);
	return status;
}

static void active_device_wait_terminal(active_device_claim_t *claim,
		uint32_t reason) {
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	zero_experimental_device_receipt_status_record_t status;
	do {
		kernel_reap_deferred(INTEGRATION_TEST_REAPER_BUDGET);
		status = active_device_status(claim);
		if(status.state == ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED)
			break;
		asm volatile("hlt");
	} while(clocksource_ns() < deadline);
	if(status.state != ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED
			|| status.cleanup_errno != 0 || status.revoke_reason != reason)
		panic("test: active device receipt not terminal state=%u reason=%u cleanup=%u",
			status.state, status.revoke_reason, status.cleanup_errno);
}

static void active_device_close_claim(active_device_claim_t *claim) {
	if(device_claim_receipt_forget_syscall(active_device_manager,
			claim->receipt) != 0)
		panic("test: active device receipt forget failed");
	if(capability_close(&active_device_manager->capabilities, claim->receipt) != 0
			|| capability_close(&active_device_manager->capabilities,
				claim->control) != 0
			|| capability_close(&active_device_manager->capabilities,
				claim->target_process) != 0
			|| capability_close(&active_device_manager->capabilities,
				claim->view) != 0)
		panic("test: active device manager capability cleanup failed");
}

static void active_device_destroy_inert(process_t *process) {
	if(!process_begin_exit(process, 0) || process_finalize_if_quiescent(process) != 0)
		panic("test: active device inert process cleanup failed");
	kobject_put(&process->object);
}

static void active_device_clean_rebind(bool vga) {
	process_t *target;
	if(process_create(&target) != 0)
		panic("test: active device rebind target create failed");
	active_device_claim_t claim = active_device_claim(vga, target,
		active_device_find_view(vga));
	if(device_claim_control_revoke_syscall(active_device_manager,
			claim.control, 47, 0) != 0)
		panic("test: active device clean rebind revoke failed");
	active_device_wait_terminal(&claim, 47);
	active_device_close_claim(&claim);
	active_device_destroy_inert(target);
}

static int64_t test_active_device_vga_resident_revoke(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *target;
	thread_t *thread = integration_test_platform_create_guest_process(
		&__ring3_spin, incbin_sizeof(ring3_spin), &target);
	active_device_claim_t claim = active_device_claim(true, target,
		active_device_find_view(true));
	zero_experimental_device_mmio_map_request_t request = {
		.size = sizeof(request), .epoch = ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH,
		.length = MEM_4K,
		.target_virtual_address = INTEGRATION_TEST_REMAP_PROBE_VADDR,
		.request_identity = claim.request_identity,
		.protections = ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_READ
			| ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_WRITE,
		.mapping_flags = ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_FIXED_NOREPLACE,
	};
	int64_t mapping = device_claim_mmio_map(target, claim.mmio, &request);
	if(mapping <= 0) panic("test: active VGA MMIO map failed status=%ld", mapping);
	pte_t *pte = paging_lookup_pte(target->address_space.pgd,
		INTEGRATION_TEST_REMAP_PROBE_VADDR);
	if(!pte || !(*pte & PAGE_P) || !(*pte & PAGE_US) || !(*pte & PAGE_RW)
			|| !(*pte & PAGE_NX) || !(*pte & PAGE_CD) || !(*pte & PAGE_WT))
		panic("test: active VGA MMIO PTE policy mismatch");
	if(thread_start(thread) != 0) panic("test: active VGA target start failed");
	integration_test_device_residency_enter(thread, &target->address_space);
	uint64_t targets = paging_test_remote_targets();
	uint64_t acknowledgements = paging_test_remote_shootdowns();
	if(device_claim_control_revoke_syscall(active_device_manager,
			claim.control, 41, 0) != 0)
		panic("test: active VGA resident revoke failed");
	uint64_t target_delta = paging_test_remote_targets() - targets;
	uint64_t acknowledgement_delta = paging_test_remote_shootdowns()
		- acknowledgements;
	integration_test_device_residency_leave();
	pte = paging_lookup_pte(target->address_space.pgd,
		INTEGRATION_TEST_REMAP_PROBE_VADDR);
	if((pte && (*pte & PAGE_P)) || target_delta == 0
			|| target_delta != acknowledgement_delta)
		panic("test: active VGA revoke coherence failed targets=%lu acks=%lu",
			target_delta, acknowledgement_delta);
	active_device_wait_terminal(&claim, 41);
	int stale_mapping = (int)device_claim_mmio_unmap_syscall(target,
		(cap_handle_t)mapping);
	if(stale_mapping != -EKEYREVOKED && stale_mapping != -ESTALE
			&& stale_mapping != -EBADF && stale_mapping != -EPIPE)
		panic("test: active VGA stale mapping remained usable status=%d",
			stale_mapping);
	if(thread_terminate(thread) != 0
			|| integration_test_platform_wait_process_death(target) != 0)
		panic("test: active VGA target cleanup failed");
	kobject_put(&thread->object);
	active_device_close_claim(&claim);
	kobject_put(&target->object);
	active_device_clean_rebind(true);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	printk("test: active epoch1 VGA resident revoke targets=%lu acks=%lu\n",
		target_delta, acknowledgement_delta);
	return integration_test_platform_drain_reclaim(baseline) ? 0 : -ENOMEM;
}

static int64_t test_active_device_com2_irq_revoke(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *target;
	if(process_create(&target) != 0) panic("test: active COM2 target create failed");
	active_device_claim_t claim = active_device_claim(false, target,
		active_device_find_view(false));
	if(device_claim_pio_write_syscall(target, claim.pio, 3, 1, 3) != 0
			|| device_claim_pio_write_syscall(target, claim.pio, 1, 1, 0) != 0
			|| device_claim_pio_write_syscall(target, claim.pio, 4, 1, 8) != 0
			|| device_claim_pio_write_syscall(target, claim.pio, 2, 1, 7) != 0
			|| device_claim_irq_arm_syscall(target, claim.irq) != 0
			|| device_claim_pio_write_syscall(target, claim.pio, 1, 1, 2) != 0)
		panic("test: active COM2 arm/delivery setup failed");
	kobject_t *irq_base = NULL;
	if(capability_lookup(&target->capabilities, claim.irq,
			KOBJECT_TYPE_DEVICE_CLAIM_IRQ_RESOURCE,
			ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_READ_DELIVERY, &irq_base) != 0)
		panic("test: active COM2 IRQ lookup failed");
	device_claim_irq_resource_object_t *irq = container_of(irq_base,
		device_claim_irq_resource_object_t, object);
	uint64_t deadline = clocksource_ns() + INTEGRATION_TEST_WATCHDOG_TIMEOUT;
	while(!atomic_load(&irq->outstanding, ATOMIC_ACQUIRE)
			&& clocksource_ns() < deadline) asm volatile("hlt");
	if(!atomic_load(&irq->outstanding, ATOMIC_ACQUIRE))
		panic("test: active COM2 IRQ delivery deadline expired");
	if(device_claim_control_revoke_syscall(active_device_manager,
			claim.control, 42, 0) != 0)
		panic("test: active COM2 outstanding revoke failed");
	active_device_wait_terminal(&claim, 42);
	if(irq->registered || irq->vector_allocated || irq->state != 3
			|| device_claim_pio_read_syscall(target, claim.pio, 0, 1)
				!= -EKEYREVOKED
			|| device_claim_irq_arm_syscall(target, claim.irq) != -EKEYREVOKED
			|| io_read8(0x2f9) != 0 || io_read8(0x2fc) != 0
			|| (io_read8(0x2fb) & 0x7f) != 3)
		panic("test: active COM2 revoke did not mask/unregister/neutralize");
	kobject_put(irq_base);
	active_device_close_claim(&claim);
	active_device_destroy_inert(target);
	active_device_clean_rebind(false);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	printk("test: active epoch1 COM2 outstanding IRQ revoke verified\n");
	return integration_test_platform_drain_reclaim(baseline) ? 0 : -ENOMEM;
}

static int64_t test_active_device_owner_death_cleanup(void) {
	uint64_t baseline = buddy_allocated_pages();
	process_t *target;
	if(process_create(&target) != 0)
		panic("test: active owner-death target create failed");
	active_device_claim_t claim = active_device_claim(false, target,
		active_device_find_view(false));
	if(!process_begin_exit(target, 0)) panic("test: active owner-death exit failed");
	active_device_wait_terminal(&claim, 6);
	if(integration_test_platform_wait_process_death(target) != 0)
		panic("test: active owner-death process did not reach DEAD");
	active_device_close_claim(&claim);
	kobject_put(&target->object);
	active_device_clean_rebind(false);
	kobject_reap(CAP_TABLE_DEFAULT_QUOTA * 4);
	printk("test: active epoch1 owner-death cleanup verified\n");
	return integration_test_platform_drain_reclaim(baseline) ? 0 : -ENOMEM;
}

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

int64_t integration_test_case_active_vga_revoke(void) {
	return test_active_device_vga_resident_revoke();
}

int64_t integration_test_case_active_com2_revoke(void) {
	return test_active_device_com2_irq_revoke();
}

int64_t integration_test_case_active_owner_death(void) {
	return test_active_device_owner_death_cleanup();
}

int64_t integration_test_case_lifetime_debt(void) {
	return test_lifetime_debt_finalizer();
}

static const integration_test_case_t tests[] = {
	/* "active_epoch1_vga_resident_revoke" */
	/* "active_epoch1_com2_irq_revoke" */
	/* "active_epoch1_owner_death" */
	{ "active_epoch1_vga_resident_revoke", integration_test_case_active_vga_revoke, 2 },
	{ "active_epoch1_com2_irq_revoke", integration_test_case_active_com2_revoke, 1 },
	{ "active_epoch1_owner_death", integration_test_case_active_owner_death, 1 },
	{ "lifetime_debt_finalizer", integration_test_case_lifetime_debt, 1 },
};

const integration_test_suite_t integration_test_device_suite = {
	.name = "device",
	.tests = tests,
	.test_count = sizeof(tests) / sizeof(tests[0]),
};
