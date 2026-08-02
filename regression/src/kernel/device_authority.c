#include <kernel/synthetic_device.h>
#include <kernel/device_test_backend.h>

#include "device_authority_internal.h"

#include <kernel/clocksource.h>
#include <kernel/cpu.h>
#include <kernel/deadline.h>
#include <kernel/device_irq_route.h>
#include <kernel/lifetime_anchor.h>
#include <kernel/process.h>
#include <kernel/sched.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/user_copy.h>
#include <kernel/wait_operation.h>
#include <kernel/wait_token_capability.h>
#include <kernel/io.h>
#include <kernel/external_vector.h>
#include <kernel/intr.h>
#include <kernel/physical_resource_registry.h>
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/integration_test.h>
#endif

#include <mm/memory_object.h>

#include <utils/atomic.h>
#include <utils/debug.h>
#include <utils/memutils.h>

#define SYNTHETIC_DEVICE_ID_FIRST UINT8_C(0x53)
#define SYNTHETIC_DEVICE_ID_LAST UINT8_C(0xa7)
#define SYNTHETIC_RESOURCE_ID UINT64_C(0x53594e5448524553)
#define PIO_DEVICE_ID_FIRST UINT8_C(0x50)
#define PIO_DEVICE_ID_LAST UINT8_C(0x32)
#define PIO_RESOURCE_ID UINT64_C(0x434f4d3250494f31)
#define COM2_IRQ_RESOURCE_ID UINT64_C(0x434f4d3249525133)
#define COM2_BASE UINT16_C(0x2f8)
#define COM2_LENGTH UINT64_C(8)
#define MMIO_DEVICE_ID_FIRST UINT8_C(0x4d)
#define MMIO_DEVICE_ID_LAST UINT8_C(0x35)
#define MMIO_RESOURCE_ID UINT64_C(0x4d4d494f54455354)
#define MMIO_TEST_PHYS_BASE UINT64_C(0x100000000)
#define ADAPTER_DEVICE_COUNT 3U

typedef struct synthetic_device_manager {
	kobject_t object;
} synthetic_device_manager_t;

typedef struct synthetic_device_proposal {
	kobject_t object;
	device_v1_claim_proposal_t proposal;
	uint64_t manager_authority;
	uint8_t pool_slot;
} synthetic_device_proposal_t;

#define SYNTHETIC_CLEANUP_GATE_COMPLETE BIT(0)
#define SYNTHETIC_CLEANUP_UNMAP_COMPLETE BIT(1)
#define SYNTHETIC_CLEANUP_TLB_COMPLETE BIT(2)
#define SYNTHETIC_CLEANUP_WAITERS_COMPLETE BIT(3)
#define SYNTHETIC_CLEANUP_IRQ_COMPLETE BIT(4)
#define SYNTHETIC_CLEANUP_UART_COMPLETE BIT(5)

#define SYNTHETIC_CLAIM_POOL_CAPACITY DEVICE_V1_MAX_CLAIMS
#define SYNTHETIC_PROPOSAL_POOL_CAPACITY DEVICE_V1_MAX_PROPOSALS
#define SYNTHETIC_RESOURCE_POOL_CAPACITY \
	(DEVICE_V1_MAX_CLAIMS * DEVICE_V1_MAX_RESOURCES)

static synthetic_device_claim_t claim_pool[SYNTHETIC_CLAIM_POOL_CAPACITY];
static synthetic_device_proposal_t proposal_pool[
	SYNTHETIC_PROPOSAL_POOL_CAPACITY];
static synthetic_device_resource_t resource_pool[
	SYNTHETIC_RESOURCE_POOL_CAPACITY];
static volatile uint32_t claim_pool_used[SYNTHETIC_CLAIM_POOL_CAPACITY];
static volatile uint32_t proposal_pool_used[SYNTHETIC_PROPOSAL_POOL_CAPACITY];
static volatile uint32_t resource_pool_used[SYNTHETIC_RESOURCE_POOL_CAPACITY];

static void *synthetic_pool_take(void *pool, size_t stride,
		volatile uint32_t *used, size_t capacity, uint8_t *out_slot) {
	for(size_t i = 0; i < capacity; i++) {
		uint32_t expected = 0;
		if(!atomic_compare_exchange_strong(&used[i], &expected, 1,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) continue;
		void *object = (uint8_t *)pool + i * stride;
		memset(object, 0, stride);
		*out_slot = (uint8_t)i;
		return object;
	}
	return NULL;
}

static void synthetic_pool_release(volatile uint32_t *used, uint8_t slot,
		size_t capacity) {
	uint32_t expected = 1;
	if(slot >= capacity || !atomic_compare_exchange_strong(&used[slot], &expected,
			0, ATOMIC_RELEASE, ATOMIC_RELAXED))
		panic("synthetic device: fixed pool release mismatch");
}

typedef struct synthetic_device_adapter {
	ranked_spinlock_t lock;
	device_v1_core_t core;
	device_v1_cleanup_plan_t cleanup_plan;
	synthetic_device_manager_t manager;
	synthetic_device_claim_t *active_claims[ADAPTER_DEVICE_COUNT];
	list_node_t waiters;
	uint64_t value;
	uint64_t notification_sequence;
	uint64_t acknowledged_sequence;
	uint32_t waiter_count;
	bool initialized;
} synthetic_device_adapter_t;

static synthetic_device_adapter_t adapter;
static device_v1_snapshot_t synthetic_snapshot;
static list_node_t synthetic_claim_reaper_queue GLOBAL_LIST_HEAD;
static irq_spinlock_t synthetic_claim_reaper_lock = {0};

static int synthetic_revoke_cleanup(synthetic_device_claim_t *claim,
	synthetic_device_wake_batch_t *batch);
void device_authority_wake_waiters(synthetic_device_wake_batch_t *batch,
	wait_result_t result);
static void synthetic_claim_drop_active_reference(
	synthetic_device_claim_t *claim);

static irq_flags_t synthetic_claim_reaper_lock_acquire(void) {
#ifdef ZERO_HOST_TEST
	raw_spinlock_acquire(&synthetic_claim_reaper_lock);
	return 0;
#else
	return irq_spinlock_acquire(&synthetic_claim_reaper_lock);
#endif
}

static void synthetic_claim_reaper_lock_release(irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	(void)flags;
	raw_spinlock_release(&synthetic_claim_reaper_lock);
#else
	irq_spinlock_release(&synthetic_claim_reaper_lock, flags);
#endif
}

static const device_v1_snapshot_t synthetic_snapshot_v1 = {
	.epoch = 1,
	.device_count = ADAPTER_DEVICE_COUNT,
	.devices = {{
		.identity = { .bytes = {
			[0] = SYNTHETIC_DEVICE_ID_FIRST,
			[15] = SYNTHETIC_DEVICE_ID_LAST,
		} },
		.generation = 1,
		.resource_count = 1,
		.resources = {{
			.identity = SYNTHETIC_RESOURCE_ID,
			.length = sizeof(uint64_t),
			.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
				| DEVICE_V1_RESOURCE_RIGHT_READ
				| DEVICE_V1_RESOURCE_RIGHT_WRITE,
			.type = DEVICE_V1_RESOURCE_BUS_CONFIG,
		}},
	}, {
		.identity = { .bytes = {
			[0] = PIO_DEVICE_ID_FIRST,
			[15] = PIO_DEVICE_ID_LAST,
		} },
		.generation = 1,
		.resource_count = 2,
		.resources = {{
			.identity = PIO_RESOURCE_ID,
			.base = COM2_BASE,
			.length = COM2_LENGTH,
			.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
				| DEVICE_V1_RESOURCE_RIGHT_READ
				| DEVICE_V1_RESOURCE_RIGHT_WRITE,
			.type = DEVICE_V1_RESOURCE_PIO,
		}, {
			.identity = COM2_IRQ_RESOURCE_ID,
			.length = 1,
			.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
				| DEVICE_V1_RESOURCE_RIGHT_BIND,
			.type = DEVICE_V1_RESOURCE_IRQ,
		}},
	}
	, {
		.identity = { .bytes = {
			[0] = MMIO_DEVICE_ID_FIRST,
			[15] = MMIO_DEVICE_ID_LAST,
		} },
		.generation = 1,
		.resource_count = 1,
		.resources = {{
			.identity = MMIO_RESOURCE_ID,
			.base = MMIO_TEST_PHYS_BASE,
			.length = MEM_4K,
			.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
				| DEVICE_V1_RESOURCE_RIGHT_READ
				| DEVICE_V1_RESOURCE_RIGHT_WRITE,
			.type = DEVICE_V1_RESOURCE_MMIO,
			.flags = PHYSICAL_RESOURCE_FLAG_TEST_ONLY
				| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE,
			.attributes = { MEM_4K, PHYSICAL_RESOURCE_CACHE_UC },
		}},
	}
	},
};

static uint64_t synthetic_token_seed(uint64_t domain) {
#ifdef ZERO_HOST_TEST
	return domain ^ UINT64_C(0x9e3779b97f4a7c15);
#else
	uint64_t seed = clocksource_read() ^ clocksource_ns() ^ domain
		^ (uintptr_t)&adapter ^ (uintptr_t)per_cpu;
#if defined(__x86_64__)
	uint32_t eax = 1, ebx, ecx, edx;
	asm volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
	if(ecx & BIT(30)) {
		uint64_t random;
		uint8_t valid;
		for(uint32_t attempt = 0; attempt < 10; attempt++) {
			asm volatile("rdrand %0; setc %1" : "=r"(random), "=qm"(valid));
			if(valid) return random ^ seed;
		}
	}
#endif
	seed ^= seed >> 30;
	seed *= UINT64_C(0xbf58476d1ce4e5b9);
	seed ^= seed >> 27;
	seed *= UINT64_C(0x94d049bb133111eb);
	seed ^= seed >> 31;
	return seed ? seed : domain;
#endif
}

irq_flags_t synthetic_lock(void) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *test_backend = device_test_backend_get();
	if(test_backend->lock && test_backend->unlock) {
		test_backend->lock();
		return 0;
	}
#endif
	return ranked_spinlock_acquire(&adapter.lock);
}

void synthetic_unlock(irq_flags_t flags) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *test_backend = device_test_backend_get();
	if(test_backend->lock && test_backend->unlock) {
		test_backend->unlock();
		return;
	}
#endif
	ranked_spinlock_release(&adapter.lock, flags);
}

static device_v1_identity_t synthetic_identity(void) {
	device_v1_identity_t identity = {0};
	identity.bytes[0] = SYNTHETIC_DEVICE_ID_FIRST;
	identity.bytes[15] = SYNTHETIC_DEVICE_ID_LAST;
	return identity;
}

static int synthetic_publish_mmio_fixture(uint64_t device_generation) {
	const device_v1_snapshot_device_t *device =
		&synthetic_snapshot.devices[ADAPTER_DEVICE_COUNT - 1];
	const device_v1_resource_descriptor_t *descriptor = &device->resources[0];
	return physical_resource_registry_publish(
		&(physical_resource_publication_t) {
			.device_identity = *(const physical_resource_identity_t *)
				&device->identity,
			.device_generation = device_generation,
			.resource_identity = descriptor->identity,
			.physical_base = descriptor->base,
			.length = descriptor->length,
			.page_granularity = descriptor->attributes[0],
			.cache_policy = descriptor->attributes[1],
			.flags = descriptor->flags,
		});
}

static int adapter_device_index(const device_v1_identity_t *identity) {
	if(!identity) return -1;
	for(uint16_t i = 0; i < adapter.core.snapshot.device_count; i++)
		if(memcmp(identity, &adapter.core.snapshot.devices[i].identity,
				sizeof(*identity)) == 0) return i;
	return -1;
}

static bool synthetic_claim_is_com2(const synthetic_device_claim_t *claim) {
	return claim && claim->device_identity.bytes[0] == PIO_DEVICE_ID_FIRST
		&& claim->device_identity.bytes[15] == PIO_DEVICE_ID_LAST;
}

device_pio_operation_gate_t *device_authority_pio_gate_locked(
		synthetic_device_claim_t *claim, uint64_t resource_identity) {
	for(uint16_t i = 0; i < claim->pio_gate_count; i++)
		if(claim->pio_gates[i].resource_identity == resource_identity)
			return &claim->pio_gates[i];
	return NULL;
}

static int synthetic_claim_pio_gates_init_locked(
		synthetic_device_claim_t *claim, int device_index) {
	const device_v1_snapshot_device_t *device =
		&adapter.core.snapshot.devices[device_index];
	for(uint16_t i = 0; i < device->resource_count; i++) {
		const device_v1_resource_descriptor_t *resource = &device->resources[i];
		if(resource->type != DEVICE_V1_RESOURCE_PIO) continue;
		if(claim->pio_gate_count == DEVICE_V1_MAX_RESOURCES)
			return -ENOSPC;
		claim->pio_gates[claim->pio_gate_count++] =
			(device_pio_operation_gate_t) {
				.resource_identity = resource->identity,
				.state = DEVICE_PIO_GATE_OPEN,
			};
	}
	return 0;
}

static bool synthetic_claim_pio_gates_close_locked(
		synthetic_device_claim_t *claim) {
	bool drained = true;
	for(uint16_t i = 0; i < claim->pio_gate_count; i++) {
		device_pio_operation_gate_t *gate = &claim->pio_gates[i];
		if(gate->state == DEVICE_PIO_GATE_OPEN)
			gate->state = gate->active ? DEVICE_PIO_GATE_CLOSING
				: DEVICE_PIO_GATE_DRAINED;
		if(gate->state != DEVICE_PIO_GATE_DRAINED) drained = false;
	}
	return drained;
}

static void synthetic_device_manager_release(kobject_t *object) {
	(void)object;
	panic("synthetic device: static manager released");
}

void device_authority_init(void) {
	if(adapter.initialized) return;
	ranked_spinlock_init(&adapter.lock, LOCK_RANK_WAIT_QUEUE,
		"synthetic_device.adapter");
	list_init(&adapter.waiters);
	list_init(&synthetic_claim_reaper_queue);
	device_v1_core_init(&adapter.core,
		synthetic_token_seed(UINT64_C(0x53594e54484c4f57)),
		synthetic_token_seed(UINT64_C(0x53594e5448484947)));
	if(synthetic_snapshot.device_count == 0)
		synthetic_snapshot = synthetic_snapshot_v1;
#if defined(QEMU_INTEGRATION_TEST) || defined(ZERO_HOST_TEST)
	int publish = synthetic_publish_mmio_fixture(1);
	if(publish != 0 && publish != -EEXIST)
		panic("synthetic device: MMIO fixture publication failed error=%d",
			publish);
#endif
	if(device_v1_snapshot_replace(&adapter.core, &synthetic_snapshot)
			!= DEVICE_V1_OK)
		panic("synthetic device: trusted snapshot rejected");
	kobject_init(&adapter.manager.object, KOBJECT_TYPE_SYNTHETIC_DEVICE_MANAGER,
		synthetic_device_manager_release);
	adapter.initialized = true;
}

int device_authority_manager_install(process_t *process,
		cap_handle_t *out_handle) {
	if(!process || !out_handle) return -EINVAL;
	device_authority_init();
	return capability_install(&process->capabilities, &adapter.manager.object,
		CAP_RIGHT_SYNTHETIC_MANAGER_ALL,
		CAP_ENTRY_DELEGATABLE | CAP_ENTRY_REVOCABLE, out_handle);
}

static int device_status_error(device_v1_status_t status) {
	switch(status) {
		case DEVICE_V1_OK: return 0;
		case DEVICE_V1_INVALID_ARGUMENT: return -EINVAL;
		case DEVICE_V1_NOT_FOUND: return -ENOENT;
		case DEVICE_V1_ALREADY_EXISTS: return -EEXIST;
		case DEVICE_V1_RESOURCE_EXHAUSTED: return -ENOSPC;
		case DEVICE_V1_STALE: return -ESTALE;
		case DEVICE_V1_TAMPERED: return -EPERM;
		case DEVICE_V1_EXPIRED: return -ETIMEDOUT;
		case DEVICE_V1_ALREADY_CLAIMED: return -EBUSY;
		case DEVICE_V1_NOT_OWNER: return -EPIPE;
		case DEVICE_V1_RIGHTS_EXPANSION: return -EPERM;
		case DEVICE_V1_RANGE_EXPANSION: return -ERANGE;
		case DEVICE_V1_GENERATION_EXHAUSTED: return -EOVERFLOW;
		case DEVICE_V1_REVOKING: return -EKEYREVOKED;
		default: return -EIO;
	}
}

int device_authority_snapshot(device_v1_snapshot_t *out_snapshot) {
	if(!out_snapshot) return -EINVAL;
	device_authority_init();
	irq_flags_t flags = synthetic_lock();
	device_v1_status_t status = device_v1_snapshot_export(&adapter.core,
		out_snapshot);
	synthetic_unlock(flags);
	return device_status_error(status);
}

int device_authority_claim_propose(process_t *owner,
		const device_v1_identity_t *device_identity,
		uint64_t manager_authority, uint64_t now_ns, uint64_t expiry_ns,
		device_v1_claim_proposal_t *out_proposal) {
	if(!owner || !manager_authority || !out_proposal) return -EINVAL;
	process_state_t state = process_state_load(owner);
	if(state != PROCESS_INERT && state != PROCESS_ACTIVE) return -EPIPE;
	device_authority_init();
	device_v1_identity_t identity = device_identity
		? *device_identity : synthetic_identity();
	irq_flags_t flags = synthetic_lock();
	device_v1_status_t status = device_v1_claim_propose(&adapter.core,
		&identity, manager_authority, owner->address_space.identity, now_ns,
		expiry_ns, out_proposal);
	synthetic_unlock(flags);
	return device_status_error(status);
}

static void synthetic_device_claim_release(kobject_t *base) {
	synthetic_device_claim_t *claim = container_of(base,
		synthetic_device_claim_t, object);
	if(claim->physical_lease.active)
		panic("synthetic device: releasing claim with physical lease");
	lifetime_subscription_unbind(&claim->owner_subscription);
	capability_dependency_detach(&claim->manager_dependency);
	synthetic_pool_release(claim_pool_used, claim->pool_slot,
		SYNTHETIC_CLAIM_POOL_CAPACITY);
}

static bool synthetic_physical_lease_retain(void *context) {
	synthetic_device_claim_t *claim = context;
	return kobject_try_get(&claim->object);
}

static void synthetic_physical_lease_release(void *context) {
	synthetic_device_claim_t *claim = context;
	kobject_put(&claim->object);
}

static int synthetic_physical_lease_revoke(void *context,
		const physical_resource_publication_t *pending_publication) {
	synthetic_device_claim_t *claim = context;
	if(!pending_publication
			|| pending_publication->device_generation != claim->generation + 1)
		return -EPERM;
	irq_flags_t flags = synthetic_lock();
	claim->registry_revoke = true;
	synthetic_unlock(flags);
	synthetic_device_wake_batch_t batch = {0};
	int ret = synthetic_revoke_cleanup(claim, &batch);
	device_authority_wake_waiters(&batch, WAIT_RESULT_REVOKED);
	if(ret == 0) {
		lifetime_subscription_unbind(&claim->owner_subscription);
		synthetic_claim_drop_active_reference(claim);
	} else if(ret != -EKEYREVOKED
			&& !device_authority_claim_queue_cleanup(claim))
		panic("synthetic device: physical revoke cleanup debt lost claim");
	return ret;
}

static void synthetic_device_proposal_release(kobject_t *base) {
	synthetic_device_proposal_t *proposal = container_of(base,
		synthetic_device_proposal_t, object);
	if(atomic_load(&proposal->object.lifecycle, ATOMIC_ACQUIRE) == KOBJECT_LIVE) {
		irq_flags_t flags = synthetic_lock();
		device_v1_status_t status = device_v1_claim_cancel(&adapter.core,
			&proposal->proposal, proposal->manager_authority);
		synthetic_unlock(flags);
		if(status != DEVICE_V1_OK && status != DEVICE_V1_STALE)
			panic("synthetic device: proposal release cancel failed status=%u",
				status);
	}
	synthetic_pool_release(proposal_pool_used, proposal->pool_slot,
		SYNTHETIC_PROPOSAL_POOL_CAPACITY);
}

static void synthetic_collect_waiters_locked(uint64_t generation,
		synthetic_device_wake_batch_t *batch) {
	list_node_t *node = adapter.waiters.next;
	while(node != &adapter.waiters) {
		synthetic_device_waiter_t *waiter = container_of(node,
			synthetic_device_waiter_t, node);
		node = node->next;
		if(waiter->resource->authority.device_generation != generation) continue;
		if(batch->count == SYNTHETIC_DEVICE_MAX_WAITERS)
			panic("synthetic device: waiter bound exceeded");
		list_remove(&waiter->node);
		list_init(&waiter->node);
		waiter->attached = false;
		waiter->resource = NULL;
		if(!wait_operation_get(waiter->operation))
			panic("synthetic device: collected waiter lost operation");
		adapter.waiter_count--;
		batch->waiters[batch->count++] = waiter;
	}
}

void device_authority_collect_resource_waiters_locked(
		synthetic_device_resource_t *resource,
		synthetic_device_wake_batch_t *batch) {
	list_node_t *head = resource->authority.resource.type == DEVICE_V1_RESOURCE_IRQ
		? &resource->irq_waiters : &adapter.waiters;
	list_node_t *node = head->next;
	while(node != head) {
		synthetic_device_waiter_t *waiter = container_of(node,
			synthetic_device_waiter_t, node);
		node = node->next;
		if(waiter->resource != resource) continue;
		if(batch->count == SYNTHETIC_DEVICE_MAX_WAITERS)
			panic("synthetic device: waiter bound exceeded");
		list_remove(&waiter->node);
		list_init(&waiter->node);
		waiter->attached = false;
		waiter->resource = NULL;
		if(!wait_operation_get(waiter->operation))
			panic("synthetic device: collected waiter lost operation");
		if(resource->authority.resource.type == DEVICE_V1_RESOURCE_IRQ)
			resource->irq_waiter_count--;
		else adapter.waiter_count--;
		batch->waiters[batch->count++] = waiter;
	}
}

void device_authority_wake_waiters(synthetic_device_wake_batch_t *batch,
		wait_result_t result) {
	for(uint32_t i = 0; i < batch->count; i++) {
		synthetic_device_waiter_t *waiter = batch->waiters[i];
		wait_operation_t *operation = waiter->operation;
		(void)wait_operation_complete(operation, result, 0);
		(void)wait_operation_participant_settle(waiter->participant);
		(void)sched_wait_operation_wake(operation);
		wait_operation_put(operation);
	}
}

static int synthetic_cleanup_stage(uint32_t stage) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(backend->cleanup_stage) return backend->cleanup_stage(stage);
#else
	(void)stage;
#endif
	return 0;
}

static int synthetic_uart_neutralize(void) {
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(!backend->pio_write || !backend->pio_read) return -ENOTSUP;
	uint32_t stale;
	int ret = backend->pio_write(COM2_BASE + 3, 1, 3);
	if(ret == 0) ret = backend->pio_write(COM2_BASE + 1, 1, 0);
	if(ret == 0) ret = backend->pio_write(COM2_BASE + 4, 1, 0);
	if(ret == 0) ret = backend->pio_write(COM2_BASE + 2, 1, 0x07);
	if(ret == 0) ret = backend->pio_read(COM2_BASE + 2, 1, &stale);
	if(ret == 0) ret = backend->pio_read(COM2_BASE + 5, 1, &stale);
	if(ret == 0) ret = backend->pio_read(COM2_BASE, 1, &stale);
	return ret;
#else
	io_write8(COM2_BASE + 3, 3);
	io_write8(COM2_BASE + 1, 0);
	io_write8(COM2_BASE + 4, 0);
	io_write8(COM2_BASE + 2, 0x07);
	(void)io_read8(COM2_BASE + 2);
	(void)io_read8(COM2_BASE + 5);
	(void)io_read8(COM2_BASE);
	return 0;
#endif
}

static int synthetic_revoke_prepare_locked(synthetic_device_claim_t *claim) {
	int device_index = adapter_device_index(&claim->device_identity);
	if(device_index < 0 || adapter.active_claims[device_index] != claim)
		return -EKEYREVOKED;
	if(!claim->revoke_prepared) {
		device_v1_cleanup_plan_t *plan = &adapter.cleanup_plan;
		device_v1_status_t status = device_v1_claim_revoke_prepare(&adapter.core,
			claim->identity, claim->owner_identity, plan);
		if(status != DEVICE_V1_OK) return device_status_error(status);
		if(plan->claim_identity != claim->identity || plan->entry_count == 0
				|| plan->entries[0].previous_generation != claim->generation)
			return -EIO;
		claim->revoking = true;
		claim->revoke_prepared = true;
	}
	return synthetic_claim_pio_gates_close_locked(claim)
		&& claim->mmio_operations == 0 ? 0 : -EBUSY;
}

static int synthetic_revoke_cleanup(synthetic_device_claim_t *claim,
		synthetic_device_wake_batch_t *batch) {
	irq_flags_t flags = synthetic_lock();
	if(claim->cleanup_running) {
		synthetic_unlock(flags);
		return -EBUSY;
	}
	claim->cleanup_running = true;
	bool resume_irq = synthetic_claim_is_com2(claim) && claim->irq_resource
		&& claim->irq_resource->irq_cleanup_debt != DEVICE_IRQ_DEBT_NONE;
	synthetic_unlock(flags);
	int ret = 0;
	if(resume_irq) {
		ret = synthetic_cleanup_stage(SYNTHETIC_DEVICE_CLEANUP_IRQ_UNREGISTER);
		if(ret == 0) ret = synthetic_revoke_irq(claim);
		if(ret == 0) claim->cleanup_complete |= SYNTHETIC_CLEANUP_IRQ_COMPLETE;
	}
	synthetic_device_resource_t *terminal_irq_put = NULL;
	flags = synthetic_lock();
	if(ret == 0) ret = synthetic_revoke_prepare_locked(claim);
	if(ret == -EKEYREVOKED && resume_irq && claim->irq_resource
			&& claim->irq_resource->irq_cleanup_debt == DEVICE_IRQ_DEBT_NONE) {
		if(claim->irq_resource->irq_waiter_count)
			panic("synthetic device: terminal IRQ rollback retained waiters");
		terminal_irq_put = claim->irq_resource;
		claim->irq_resource = NULL;
	}
	bool close_gate_stage = ret == 0
		&& !(claim->cleanup_complete & SYNTHETIC_CLEANUP_GATE_COMPLETE);
	synthetic_unlock(flags);
	if(terminal_irq_put) kobject_put(&terminal_irq_put->object);
	if(close_gate_stage) {
		ret = synthetic_cleanup_stage(SYNTHETIC_DEVICE_CLEANUP_GATE_CLOSE);
		if(ret == 0) {
			flags = synthetic_lock();
			claim->cleanup_complete |= SYNTHETIC_CLEANUP_GATE_COMPLETE;
			synthetic_unlock(flags);
		}
	}
	if(ret == 0 && synthetic_claim_is_com2(claim)
			&& !(claim->cleanup_complete & SYNTHETIC_CLEANUP_IRQ_COMPLETE)) {
		ret = synthetic_cleanup_stage(SYNTHETIC_DEVICE_CLEANUP_IRQ_UNREGISTER);
		if(ret == 0) ret = synthetic_revoke_irq(claim);
		if(ret == 0) claim->cleanup_complete |= SYNTHETIC_CLEANUP_IRQ_COMPLETE;
	}
	if(ret == 0 && synthetic_claim_is_com2(claim)
			&& !(claim->cleanup_complete & SYNTHETIC_CLEANUP_UART_COMPLETE)) {
		ret = synthetic_cleanup_stage(SYNTHETIC_DEVICE_CLEANUP_UART_NEUTRALIZE);
		if(ret == 0) ret = synthetic_uart_neutralize();
		if(ret == 0) claim->cleanup_complete |= SYNTHETIC_CLEANUP_UART_COMPLETE;
	}
	synthetic_device_resource_t *irq_resource_put = NULL;
	flags = synthetic_lock();
	if(ret == 0 && !(claim->cleanup_complete & SYNTHETIC_CLEANUP_WAITERS_COMPLETE)) {
		ret = synthetic_cleanup_stage(SYNTHETIC_DEVICE_CLEANUP_WAITER_REVOKE);
		if(ret == 0) {
			adapter.value = 0;
			adapter.notification_sequence = 0;
			adapter.acknowledged_sequence = 0;
			synthetic_collect_waiters_locked(claim->generation, batch);
			if(claim->irq_resource) {
				device_authority_collect_resource_waiters_locked(
					claim->irq_resource, batch);
				claim->irq_resource->irq_sequence = 0;
				claim->irq_resource->irq_acknowledged_sequence = 0;
				irq_resource_put = claim->irq_resource;
				claim->irq_resource = NULL;
			}
			claim->cleanup_complete |= SYNTHETIC_CLEANUP_WAITERS_COMPLETE;
		}
	}
	synthetic_unlock(flags);
	if(irq_resource_put) kobject_put(&irq_resource_put->object);
	if(ret == 0 && !(claim->cleanup_complete & SYNTHETIC_CLEANUP_UNMAP_COMPLETE)) {
		ret = synthetic_cleanup_stage(SYNTHETIC_DEVICE_CLEANUP_MMIO_UNMAP);
		if(ret == 0) ret = device_authority_mmio_revoke_mappings(claim);
		if(ret == 0) claim->cleanup_complete |= SYNTHETIC_CLEANUP_UNMAP_COMPLETE;
	}
	if(ret == 0 && !(claim->cleanup_complete & SYNTHETIC_CLEANUP_TLB_COMPLETE)) {
		ret = synthetic_cleanup_stage(SYNTHETIC_DEVICE_CLEANUP_TLB_ACK);
		if(ret == 0) claim->cleanup_complete |= SYNTHETIC_CLEANUP_TLB_COMPLETE;
	}
	bool release_physical_lease = false;
#if defined(QEMU_INTEGRATION_TEST) || defined(ZERO_HOST_TEST)
	bool publish_mmio_fixture = false;
	uint64_t publish_generation = 0;
#endif
	flags = synthetic_lock();
	if(ret == 0 && !list_empty(&claim->mappings)) ret = -EBUSY;
	if(ret == 0) {
		device_v1_status_t status = device_v1_claim_revoke_commit(&adapter.core,
			claim->identity, claim->owner_identity);
		ret = device_status_error(status);
		if(ret == 0) {
			int device_index = adapter_device_index(&claim->device_identity);
			if(device_index < 0 || adapter.active_claims[device_index] != claim)
				panic("synthetic device: revoke commit lost active claim");
			adapter.active_claims[device_index] = NULL;
			if(claim->device_identity.bytes[0] == MMIO_DEVICE_ID_FIRST
					&& claim->device_identity.bytes[15] == MMIO_DEVICE_ID_LAST) {
				release_physical_lease = claim->physical_lease.active;
#if defined(QEMU_INTEGRATION_TEST) || defined(ZERO_HOST_TEST)
				publish_generation =
					adapter.core.snapshot.devices[device_index].generation;
				publish_mmio_fixture = true;
#endif
			}
		}
	}
	claim->cleanup_running = false;
	synthetic_unlock(flags);
	if(release_physical_lease)
		physical_resource_registry_lease_release(&claim->physical_lease);
#if defined(QEMU_INTEGRATION_TEST) || defined(ZERO_HOST_TEST)
	if(ret == 0 && publish_mmio_fixture) {
		int publish = synthetic_publish_mmio_fixture(publish_generation);
		if(publish != 0) ret = publish;
	}
#endif
	return ret;
}

static void synthetic_claim_drop_active_reference(
		synthetic_device_claim_t *claim) {
	irq_flags_t flags = synthetic_claim_reaper_lock_acquire();
	bool drop = claim->active_reference_held;
	claim->active_reference_held = false;
	synthetic_claim_reaper_lock_release(flags);
	if(drop) kobject_put(&claim->object);
}

bool device_authority_claim_queue_cleanup(synthetic_device_claim_t *claim) {
	irq_flags_t flags = synthetic_claim_reaper_lock_acquire();
	if(claim->reap_queued) {
		synthetic_claim_reaper_lock_release(flags);
		return true;
	}
	if(!kobject_try_get(&claim->object)) {
		synthetic_claim_reaper_lock_release(flags);
		return false;
	}
	claim->reap_queued = true;
	list_append(&synthetic_claim_reaper_queue, &claim->reap_node);
	synthetic_claim_reaper_lock_release(flags);
	return true;
}

static lifetime_death_result_t synthetic_device_owner_death_callback(
		kobject_t *subscriber, void *context) {
	(void)context;
	synthetic_device_claim_t *claim = container_of(subscriber,
		synthetic_device_claim_t, object);
	/* Owner death can run on a syscall/IRQ dispatch stack. */
#ifndef ZERO_HOST_TEST
	if(claim->irq_resource && per_cpu->interrupt_dispatch_depth != 0) {
		irq_flags_t flags = synthetic_lock();
		int ret = synthetic_revoke_prepare_locked(claim);
		synthetic_unlock(flags);
		if(ret == -EKEYREVOKED) {
			synthetic_claim_drop_active_reference(claim);
			return LIFETIME_DEATH_COMPLETE;
		}
		if(!device_authority_claim_queue_cleanup(claim))
			panic("synthetic device: owner cleanup debt lost claim");
		return LIFETIME_DEATH_CLEANUP_DEBT;
	}
#endif
	synthetic_device_wake_batch_t batch = {0};
	int ret = synthetic_revoke_cleanup(claim, &batch);
	device_authority_wake_waiters(&batch, WAIT_RESULT_REVOKED);
	if(ret == 0) synthetic_claim_drop_active_reference(claim);
	else if(!device_authority_claim_queue_cleanup(claim))
		panic("synthetic device: owner cleanup debt lost claim");
	return ret == 0 ? LIFETIME_DEATH_COMPLETE
		: LIFETIME_DEATH_CLEANUP_DEBT;
}

static void synthetic_device_manager_detached(void *context, int error) {
	(void)error;
	synthetic_device_claim_t *claim = context;
	synthetic_device_wake_batch_t batch = {0};
	int ret = synthetic_revoke_cleanup(claim, &batch);
	device_authority_wake_waiters(&batch, WAIT_RESULT_REVOKED);
	if(ret == 0) {
		lifetime_subscription_unbind(&claim->owner_subscription);
		synthetic_claim_drop_active_reference(claim);
		return;
	}
	(void)device_authority_claim_queue_cleanup(claim);
}

void device_authority_reap(size_t budget) {
	while(budget-- > 0) {
		irq_flags_t flags = synthetic_claim_reaper_lock_acquire();
		list_node_t *node = list_pop(&synthetic_claim_reaper_queue);
		synthetic_claim_reaper_lock_release(flags);
		if(!node) break;
		synthetic_device_claim_t *claim = container_of(node,
			synthetic_device_claim_t, reap_node);
		synthetic_device_wake_batch_t batch = {0};
		int ret = synthetic_revoke_cleanup(claim, &batch);
		device_authority_wake_waiters(&batch, WAIT_RESULT_REVOKED);
		if(ret != 0 && ret != -EKEYREVOKED) {
			flags = synthetic_claim_reaper_lock_acquire();
			list_append(&synthetic_claim_reaper_queue, &claim->reap_node);
			synthetic_claim_reaper_lock_release(flags);
			continue;
		}
		flags = synthetic_claim_reaper_lock_acquire();
		claim->reap_queued = false;
		synthetic_claim_reaper_lock_release(flags);
		if(ret == 0 || ret == -EKEYREVOKED) {
			lifetime_subscription_cleanup_complete(&claim->owner_subscription);
			lifetime_subscription_unbind(&claim->owner_subscription);
			synthetic_claim_drop_active_reference(claim);
		}
		/* Drop the typed reaper queue reference. */
		kobject_put(&claim->object);
	}
#ifndef ZERO_HOST_TEST
#endif
}

#ifdef QEMU_INTEGRATION_TEST
void synthetic_device_dump_process_claims(process_t *owner) {
	irq_flags_t flags = synthetic_lock();
	for(size_t i = 0; i < ADAPTER_DEVICE_COUNT; i++) {
		synthetic_device_claim_t *claim = adapter.active_claims[i];
		if(!claim || claim->owner != owner) continue;
		synthetic_device_resource_t *irq = claim->irq_resource;
		printk("test: phase5 claim slot=%zu generation=%lu revoking=%u "
			"prepared=%u running=%u complete=%x queued=%u active_ref=%u "
			"irq={state=%u debt=%u waiters=%u sequence=%lu ack=%lu}\n",
			i, claim->generation, claim->revoking, claim->revoke_prepared,
			claim->cleanup_running, claim->cleanup_complete, claim->reap_queued,
			claim->active_reference_held,
			irq ? irq->irq_state : DEVICE_IRQ_DETACHED,
			irq ? irq->irq_cleanup_debt : DEVICE_IRQ_DEBT_NONE,
			irq ? irq->irq_waiter_count : 0,
			irq ? irq->irq_sequence : 0,
			irq ? irq->irq_acknowledged_sequence : 0);
	}
	synthetic_unlock(flags);
}
#endif

int device_authority_claim_accept(process_t *installer, process_t *owner,
		const device_v1_claim_proposal_t *proposal, uint64_t manager_authority,
		uint64_t now_ns, uint64_t rights, uint32_t capability_flags,
		cap_handle_t *out_handle) {
	if(!installer || !owner || !proposal || !out_handle || rights == 0
			|| manager_authority == 0
			|| (rights & ~CAP_RIGHT_SYNTHETIC_CLAIM_ALL)
			|| !(rights & CAP_RIGHT_CLOSE)
			|| !(rights & (CAP_RIGHT_SYNTHETIC_CLAIM_DERIVE
				| CAP_RIGHT_SYNTHETIC_CLAIM_REVOKE))
			|| (capability_flags & ~CAP_ENTRY_FLAGS_MASK)) return -EINVAL;
	*out_handle = CAP_HANDLE_INVALID;
	process_state_t state = process_state_load(owner);
	if(state != PROCESS_INERT && state != PROCESS_ACTIVE) return -EPIPE;
	uint8_t claim_slot;
	synthetic_device_claim_t *claim = synthetic_pool_take(claim_pool,
		sizeof(*claim), claim_pool_used, SYNTHETIC_CLAIM_POOL_CAPACITY,
		&claim_slot);
	if(!claim) return -ENOMEM;
	claim->pool_slot = claim_slot;
	list_init(&claim->mappings);
	list_init(&claim->reap_node);
	lifetime_subscription_init(&claim->owner_subscription);
	capability_dependency_init(&claim->manager_dependency);
	kobject_init(&claim->object, KOBJECT_TYPE_SYNTHETIC_DEVICE_CLAIM,
		synthetic_device_claim_release);
	int ret = lifetime_anchor_bind(&owner->lifetime_anchor,
		&claim->owner_subscription, &claim->object,
		synthetic_device_owner_death_callback, NULL);
	if(ret != 0) {
		irq_flags_t flags = synthetic_lock();
		device_v1_status_t cancel_status = device_v1_claim_cancel(&adapter.core,
			proposal, manager_authority);
		synthetic_unlock(flags);
		if(cancel_status != DEVICE_V1_OK && cancel_status != DEVICE_V1_STALE)
			panic("synthetic device: owner bind token cancel failed status=%u",
				cancel_status);
		atomic_store(&claim->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
		kobject_put(&claim->object);
		return ret;
	}
	claim->owner = owner;
	irq_flags_t flags = synthetic_lock();
	device_v1_claim_t core_claim;
	device_v1_status_t status = device_v1_claim_accept(&adapter.core, proposal,
		manager_authority, now_ns, &core_claim);
	ret = device_status_error(status);
	int device_index = ret == 0
		? adapter_device_index(&core_claim.members[0].identity) : -1;
	if(ret == 0 && (device_index < 0 || adapter.active_claims[device_index]
			|| core_claim.member_count != 1
			|| core_claim.owner_identity != owner->address_space.identity)) {
		if(device_v1_claim_revoke_prepare(&adapter.core, core_claim.identity,
				core_claim.owner_identity, &adapter.cleanup_plan) == DEVICE_V1_OK)
			(void)device_v1_claim_revoke_commit(&adapter.core,
				core_claim.identity, core_claim.owner_identity);
		ret = -EPERM;
	}
	if(ret == 0) {
		if(!kobject_try_get(&claim->object))
			panic("synthetic device: live claim lost before publish");
		claim->identity = core_claim.identity;
		claim->owner_identity = core_claim.owner_identity;
		claim->generation = core_claim.members[0].generation;
		claim->device_identity = core_claim.members[0].identity;
		ret = synthetic_claim_pio_gates_init_locked(claim, device_index);
		if(ret == 0) {
			adapter.active_claims[device_index] = claim;
			claim->active_reference_held = true;
		}
	}
	synthetic_unlock(flags);
	if(ret == 0) {
		state = process_state_load(owner);
		if(state != PROCESS_INERT && state != PROCESS_ACTIVE) {
			synthetic_device_wake_batch_t batch = {0};
			int revoke_ret = synthetic_revoke_cleanup(claim, &batch);
			device_authority_wake_waiters(&batch, WAIT_RESULT_REVOKED);
			if(revoke_ret == 0) {
				synthetic_claim_drop_active_reference(claim);
				ret = -EPIPE;
			} else if(revoke_ret == -EKEYREVOKED) ret = -EPIPE;
			else ret = revoke_ret;
		}
	}
	if(ret == 0) ret = capability_install(&installer->capabilities,
		&claim->object, rights, capability_flags, out_handle);
	if(ret == 0) {
		flags = synthetic_lock();
		int index = adapter_device_index(&claim->device_identity);
		bool active = index >= 0 && adapter.active_claims[index] == claim;
		synthetic_unlock(flags);
		if(!active) {
			if(capability_close(&installer->capabilities, *out_handle) != 0)
				panic("synthetic device: accept rollback close failed");
			*out_handle = CAP_HANDLE_INVALID;
			ret = -EPIPE;
		}
	}
	if(ret != 0 && claim->identity != 0) {
		synthetic_device_wake_batch_t batch = {0};
		int revoke_ret = synthetic_revoke_cleanup(claim, &batch);
		device_authority_wake_waiters(&batch, WAIT_RESULT_REVOKED);
		if(revoke_ret == 0) synthetic_claim_drop_active_reference(claim);
		else if(revoke_ret != -EKEYREVOKED)
			panic("synthetic device: accept rollback revoke failed error=%d",
				revoke_ret);
	}
	if(ret != 0)
		lifetime_subscription_unbind(&claim->owner_subscription);
	kobject_put(&claim->object);
	return ret;
}

static void synthetic_device_resource_release(kobject_t *base) {
	synthetic_device_resource_t *resource = container_of(base,
		synthetic_device_resource_t, object);
	if(resource->irq_state != DEVICE_IRQ_DETACHED || resource->irq_waiter_count
			|| resource->irq_vector_allocated
			|| resource->irq_cleanup_debt != DEVICE_IRQ_DEBT_NONE)
		panic("synthetic device: releasing live IRQ resource");
	kobject_put(&resource->claim->object);
	synthetic_pool_release(resource_pool_used, resource->pool_slot,
		SYNTHETIC_RESOURCE_POOL_CAPACITY);
}

int device_resource_derive(process_t *installer,
		synthetic_device_claim_t *claim,
		const device_v1_resource_authority_t *request, uint64_t rights,
		uint32_t capability_flags, cap_handle_t *out_handle) {
	if(!installer || !claim || !request || !out_handle || rights == 0
			|| (capability_flags & ~CAP_ENTRY_FLAGS_MASK)) return -EINVAL;
	bool irq = request->resource.identity == COM2_IRQ_RESOURCE_ID;
	if((rights & ~(CAP_RIGHT_DEVICE_PIO_ALL | CAP_RIGHT_DEVICE_MMIO_RESOURCE_ALL
			| CAP_RIGHT_DEVICE_IRQ_ALL | CAP_RIGHT_SYNTHETIC_DEVICE_ALL)) != 0)
		return -EINVAL;
	if((rights & (CAP_RIGHT_SYNTHETIC_READ | CAP_RIGHT_DEVICE_PIO_READ))
			&& !(request->resource.rights & DEVICE_V1_RESOURCE_RIGHT_READ))
		return -EPERM;
	if((rights & (CAP_RIGHT_SYNTHETIC_WRITE | CAP_RIGHT_DEVICE_PIO_WRITE))
			&& !(request->resource.rights & DEVICE_V1_RESOURCE_RIGHT_WRITE))
		return -EPERM;
	if((rights & (CAP_RIGHT_SYNTHETIC_WAIT | CAP_RIGHT_SYNTHETIC_ACK))
			&& !(request->resource.rights & DEVICE_V1_RESOURCE_RIGHT_INSPECT))
		return -EPERM;
	*out_handle = CAP_HANDLE_INVALID;
	uint8_t resource_slot;
	synthetic_device_resource_t *resource = synthetic_pool_take(resource_pool,
		sizeof(*resource), resource_pool_used, SYNTHETIC_RESOURCE_POOL_CAPACITY,
		&resource_slot);
	if(!resource) return -ENOMEM;
	resource->pool_slot = resource_slot;
	list_init(&resource->irq_waiters);
	kobject_init(&resource->object, irq ? KOBJECT_TYPE_DEVICE_IRQ_RESOURCE
		: KOBJECT_TYPE_SYNTHETIC_DEVICE_RESOURCE,
		synthetic_device_resource_release);
	if(!kobject_try_get(&claim->object)) {
		atomic_store(&resource->object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
		kobject_put(&resource->object);
		return -EKEYREVOKED;
	}
	resource->claim = claim;
	irq_flags_t flags = synthetic_lock();
	device_v1_status_t status = device_v1_resource_derive(&adapter.core,
		claim->identity, claim->owner_identity, &request->device_identity,
		request->resource.identity, request->resource.base,
		request->resource.length, request->resource.rights, &resource->authority);
	int ret = device_status_error(status);
	uint32_t type = ret == 0 ? resource->authority.resource.type : 0;
	if(ret == 0 && type == DEVICE_V1_RESOURCE_MMIO)
		resource->object.type = KOBJECT_TYPE_DEVICE_MMIO_RESOURCE;
	if(ret == 0 && type == DEVICE_V1_RESOURCE_MMIO) {
		int index = adapter_device_index(&request->device_identity);
		const device_v1_resource_descriptor_t *full = NULL;
		if(index >= 0) {
			const device_v1_snapshot_device_t *device =
				&adapter.core.snapshot.devices[index];
			for(uint16_t i = 0; i < device->resource_count; i++)
				if(device->resources[i].identity == request->resource.identity) {
					full = &device->resources[i];
					break;
				}
		}
		if(!full) ret = -ENOENT;
		else if(claim->physical_lease.active) {
			ret = physical_resource_registry_validate_claim(&claim->physical_claim);
			if(ret == 0) resource->physical_claim = claim->physical_claim;
		} else {
			physical_resource_mmio_request_t physical_request = {
				.resource_identity = full->identity,
				.physical_base = full->base,
				.length = full->length,
				.page_granularity = full->attributes[0],
				.cache_policy = full->attributes[1],
				.flags = full->flags,
			};
			ret = physical_resource_registry_claim_mmio_subscribe(
				(const physical_resource_identity_t *)&request->device_identity,
				resource->authority.device_generation, &physical_request,
				&claim->physical_lease, synthetic_physical_lease_retain,
				synthetic_physical_lease_release, synthetic_physical_lease_revoke,
				claim, &claim->physical_claim);
			if(ret == 0) resource->physical_claim = claim->physical_claim;
		}
	}
	if(ret == 0) {
		uint64_t allowed = type == DEVICE_V1_RESOURCE_PIO
			? CAP_RIGHT_DEVICE_PIO_ALL
			: type == DEVICE_V1_RESOURCE_MMIO
				? CAP_RIGHT_DEVICE_MMIO_RESOURCE_ALL
				: type == DEVICE_V1_RESOURCE_IRQ
					? CAP_RIGHT_DEVICE_IRQ_ALL
				: CAP_RIGHT_SYNTHETIC_DEVICE_ALL;
		if((rights & ~allowed) != 0
				|| (type == DEVICE_V1_RESOURCE_PIO
					&& !(rights & (CAP_RIGHT_DEVICE_PIO_READ
						| CAP_RIGHT_DEVICE_PIO_WRITE)))
				|| (type == DEVICE_V1_RESOURCE_MMIO
					&& !(rights & CAP_RIGHT_DEVICE_MMIO_MAP))
				|| (type == DEVICE_V1_RESOURCE_IRQ
					&& !(rights & (CAP_RIGHT_DEVICE_IRQ_ARM
						| CAP_RIGHT_DEVICE_IRQ_WAIT
						| CAP_RIGHT_DEVICE_IRQ_ACK_AND_UNMASK
						| CAP_RIGHT_DEVICE_IRQ_MASK)))
				|| (type != DEVICE_V1_RESOURCE_PIO
					&& type != DEVICE_V1_RESOURCE_MMIO
					&& type != DEVICE_V1_RESOURCE_IRQ
					&& !(rights & (CAP_RIGHT_SYNTHETIC_READ
						| CAP_RIGHT_SYNTHETIC_WRITE | CAP_RIGHT_SYNTHETIC_WAIT
						| CAP_RIGHT_SYNTHETIC_ACK)))) ret = -EINVAL;
	}
	int device_index = adapter_device_index(&claim->device_identity);
	if(ret == 0 && (device_index < 0
			|| adapter.active_claims[device_index] != claim)) ret = -EKEYREVOKED;
	if(ret == 0 && type == DEVICE_V1_RESOURCE_IRQ) {
		if(claim->irq_resource || claim->irq_installing) ret = -EBUSY;
		else claim->irq_installing = true;
	}
	synthetic_unlock(flags);
	if(ret == 0 && type == DEVICE_V1_RESOURCE_IRQ) {
		if(resource->authority.resource.base != 0
				|| resource->authority.resource.length != 1) ret = -EPERM;
		if(ret == 0) ret = device_irq_route_isa(3, &resource->irq_ctrl_data,
			&resource->irq_gsi);
		if(ret == 0) ret = external_vector_allocate(&resource->irq_vector);
		if(ret == 0) {
			flags = synthetic_lock();
			resource->irq_vector_allocated = true;
			synthetic_unlock(flags);
		}
		if(ret == 0) ret = device_irq_register_masked(resource->irq_vector,
			synthetic_irq_dispatch, resource, resource->irq_ctrl_data);
		if(ret == 0) {
			flags = synthetic_lock();
			resource->irq_state = DEVICE_IRQ_MASKED;
			synthetic_unlock(flags);
#ifdef ZERO_HOST_TEST
			const device_test_backend_t *backend = device_test_backend_get();
			if(backend->irq_registered) backend->irq_registered(claim);
#endif
			flags = synthetic_lock();
			if(claim->revoking) ret = -EKEYREVOKED;
			else if(!kobject_try_get(&resource->object)) ret = -EKEYREVOKED;
			else {
				claim->irq_resource = resource;
				claim->irq_installing = false;
			}
			synthetic_unlock(flags);
		}
		if(ret != 0) {
			flags = synthetic_lock();
			bool registered = resource->irq_state == DEVICE_IRQ_MASKED;
			bool allocated = resource->irq_vector_allocated;
			if(registered) {
				resource->irq_state = DEVICE_IRQ_REVOKING;
				resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_UNREGISTER;
			}
			synthetic_unlock(flags);
			int rollback = 0;
			if(registered) {
				rollback = device_irq_unregister(resource->irq_vector,
					synthetic_irq_dispatch, resource);
				if(rollback == 0 || rollback == -ENOENT) {
					flags = synthetic_lock();
					resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_VECTOR;
					synthetic_unlock(flags);
					rollback = 0;
				}
			} else if(allocated) {
				flags = synthetic_lock();
				resource->irq_state = DEVICE_IRQ_REVOKING;
				resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_VECTOR;
				synthetic_unlock(flags);
			}
			if(rollback == 0 && allocated) {
				rollback = registered
					? external_vector_retire(resource->irq_vector)
					: external_vector_cancel(resource->irq_vector);
				if(rollback == -ENOENT) rollback = 0;
			}
			flags = synthetic_lock();
			if(rollback == 0) {
				resource->irq_state = DEVICE_IRQ_DETACHED;
				resource->irq_vector_allocated = false;
				resource->irq_cleanup_debt = DEVICE_IRQ_DEBT_NONE;
				claim->irq_installing = false;
			} else {
				resource->irq_state = DEVICE_IRQ_REVOKING;
				if(resource->irq_cleanup_debt == DEVICE_IRQ_DEBT_NONE)
					resource->irq_cleanup_debt = allocated
						? DEVICE_IRQ_DEBT_VECTOR : DEVICE_IRQ_DEBT_UNREGISTER;
				claim->cleanup_complete &= ~SYNTHETIC_CLEANUP_IRQ_COMPLETE;
				if(!claim->irq_resource) {
					if(!kobject_try_get(&resource->object))
						panic("synthetic device: IRQ rollback lost resource");
					claim->irq_resource = resource;
				}
				claim->irq_installing = false;
				claim->revoking = true;
			}
			synthetic_unlock(flags);
			if(rollback != 0) ret = rollback;
			if(rollback != 0 && !device_authority_claim_queue_cleanup(claim))
				panic("synthetic device: IRQ register rollback debt lost claim");
		}
	}
	if(ret == 0) ret = capability_install(&installer->capabilities,
		&resource->object, rights, capability_flags, out_handle);
	if(ret != 0 && type == DEVICE_V1_RESOURCE_IRQ) {
		flags = synthetic_lock();
		bool published = claim->irq_resource == resource;
		synthetic_unlock(flags);
		if(published) {
			int rollback = synthetic_revoke_irq(claim);
			if(rollback != 0) {
				ret = rollback;
				flags = synthetic_lock();
				claim->revoking = true;
				synthetic_unlock(flags);
				if(!device_authority_claim_queue_cleanup(claim))
					panic("synthetic device: IRQ install rollback debt lost claim");
			} else {
				flags = synthetic_lock();
				claim->irq_resource = NULL;
				synthetic_unlock(flags);
				kobject_put(&resource->object);
			}
		}
	}
	kobject_put(&resource->object);
	return ret;
}

int device_authority_claim_revoke(synthetic_device_claim_t *claim) {
	if(!claim) return -EINVAL;
	synthetic_device_wake_batch_t batch = {0};
	int ret = synthetic_revoke_cleanup(claim, &batch);
	device_authority_wake_waiters(&batch, WAIT_RESULT_REVOKED);
	if(ret == 0) {
		lifetime_subscription_unbind(&claim->owner_subscription);
		synthetic_claim_drop_active_reference(claim);
	} else if(ret != -EKEYREVOKED
			&& !device_authority_claim_queue_cleanup(claim))
		panic("synthetic device: explicit revoke cleanup debt lost claim");
	return ret;
}

int device_authority_resource_validate(synthetic_device_resource_t *resource,
		process_t *caller) {
	if(!resource || !caller) return -EINVAL;
	irq_flags_t flags = synthetic_lock();
	int device_index = adapter_device_index(&resource->claim->device_identity);
	bool active = device_index >= 0
		&& adapter.active_claims[device_index] == resource->claim
		&& !resource->claim->revoking
		&& resource->authority.claim_identity == resource->claim->identity
		&& resource->authority.device_generation == resource->claim->generation;
	synthetic_unlock(flags);
	if(!active) return -EKEYREVOKED;
	if(resource->claim->owner != caller) return -EPIPE;
	process_state_t state = process_state_load(caller);
	return state == PROCESS_INERT || state == PROCESS_ACTIVE ? 0 : -EPIPE;
}

bool device_authority_resource_active_locked(
		synthetic_device_resource_t *resource) {
	int device_index = adapter_device_index(&resource->claim->device_identity);
	return device_index >= 0
		&& adapter.active_claims[device_index] == resource->claim
		&& !resource->claim->revoking
		&& resource->authority.claim_identity == resource->claim->identity
		&& resource->authority.owner_identity == resource->claim->owner_identity
		&& resource->authority.device_generation == resource->claim->generation;
}

int synthetic_device_read(synthetic_device_resource_t *resource,
		process_t *caller, uint64_t *out_value, uint64_t *out_sequence) {
	if(!out_value || !out_sequence) return -EINVAL;
	int ret = device_authority_resource_validate(resource, caller);
	if(ret != 0) return ret;
	irq_flags_t flags = synthetic_lock();
	int device_index = adapter_device_index(&resource->claim->device_identity);
	if(device_index < 0 || adapter.active_claims[device_index] != resource->claim
			|| resource->claim->revoking)
		ret = -EKEYREVOKED;
	else {
		*out_value = adapter.value;
		*out_sequence = adapter.notification_sequence;
	}
	synthetic_unlock(flags);
	return ret;
}

int synthetic_device_write(synthetic_device_resource_t *resource,
		process_t *caller, uint64_t value) {
	int ret = device_authority_resource_validate(resource, caller);
	if(ret != 0) return ret;
	synthetic_device_wake_batch_t batch = {0};
	irq_flags_t flags = synthetic_lock();
	int device_index = adapter_device_index(&resource->claim->device_identity);
	if(device_index < 0 || adapter.active_claims[device_index] != resource->claim
			|| resource->claim->revoking)
		ret = -EKEYREVOKED;
	else if(adapter.notification_sequence == UINT64_MAX) ret = -EOVERFLOW;
	else {
		adapter.value = value;
		adapter.notification_sequence++;
		synthetic_collect_waiters_locked(resource->claim->generation, &batch);
	}
	synthetic_unlock(flags);
	device_authority_wake_waiters(&batch, WAIT_RESULT_CONDITION);
	return ret;
}

int synthetic_device_notification_probe(synthetic_device_resource_t *resource,
		process_t *caller, uint64_t *out_sequence) {
	if(!out_sequence) return -EINVAL;
	int ret = device_authority_resource_validate(resource, caller);
	if(ret != 0) return ret;
	irq_flags_t flags = synthetic_lock();
	int device_index = adapter_device_index(&resource->claim->device_identity);
	if(device_index < 0 || adapter.active_claims[device_index] != resource->claim
			|| resource->claim->revoking)
		ret = -EKEYREVOKED;
	else if(adapter.notification_sequence == adapter.acknowledged_sequence)
		ret = -EAGAIN;
	else *out_sequence = adapter.notification_sequence;
	synthetic_unlock(flags);
	return ret;
}

int synthetic_device_ack(synthetic_device_resource_t *resource,
		process_t *caller, uint64_t sequence) {
	if(sequence == 0) return -EINVAL;
	int ret = device_authority_resource_validate(resource, caller);
	if(ret != 0) return ret;
	irq_flags_t flags = synthetic_lock();
	int device_index = adapter_device_index(&resource->claim->device_identity);
	if(device_index < 0 || adapter.active_claims[device_index] != resource->claim
			|| resource->claim->revoking)
		ret = -EKEYREVOKED;
	else if(adapter.notification_sequence == adapter.acknowledged_sequence)
		ret = -EAGAIN;
	else if(sequence != adapter.notification_sequence) ret = -ESTALE;
	else adapter.acknowledged_sequence = sequence;
	synthetic_unlock(flags);
	return ret;
}

void synthetic_device_waiter_init(synthetic_device_waiter_t *waiter) {
	if(!waiter) return;
	memset(waiter, 0, sizeof(*waiter));
	list_init(&waiter->node);
}

int synthetic_device_waiter_attach(synthetic_device_resource_t *resource,
		process_t *caller, synthetic_device_waiter_t *waiter,
		wait_operation_t *operation,
		wait_operation_participant_t *participant) {
	if(!waiter || !operation || !participant || waiter->attached) return -EINVAL;
	int ret = device_authority_resource_validate(resource, caller);
	if(ret != 0) return ret;
	irq_flags_t flags = synthetic_lock();
	int device_index = adapter_device_index(&resource->claim->device_identity);
	if(device_index < 0 || adapter.active_claims[device_index] != resource->claim
			|| resource->claim->revoking)
		ret = -EKEYREVOKED;
	else if(resource->authority.resource.type == DEVICE_V1_RESOURCE_IRQ
			&& resource->irq_sequence != resource->irq_acknowledged_sequence) ret = 1;
	else if(resource->authority.resource.type != DEVICE_V1_RESOURCE_IRQ
			&& adapter.notification_sequence != adapter.acknowledged_sequence) ret = 1;
	else if((resource->authority.resource.type == DEVICE_V1_RESOURCE_IRQ
			? resource->irq_waiter_count : adapter.waiter_count)
			>= SYNTHETIC_DEVICE_MAX_WAITERS) ret = -ENOSPC;
	else {
		waiter->resource = resource;
		waiter->operation = operation;
		waiter->participant = participant;
		waiter->attached = true;
		if(resource->authority.resource.type == DEVICE_V1_RESOURCE_IRQ) {
			list_append(&resource->irq_waiters, &waiter->node);
			resource->irq_waiter_count++;
		} else {
			list_append(&adapter.waiters, &waiter->node);
			adapter.waiter_count++;
		}
		ret = 0;
	}
	synthetic_unlock(flags);
	return ret;
}

bool synthetic_device_waiter_try_detach(synthetic_device_waiter_t *waiter) {
	if(!waiter) return false;
	irq_flags_t flags = synthetic_lock();
	if(waiter->attached) {
		synthetic_device_resource_t *resource = waiter->resource;
		list_remove(&waiter->node);
		list_init(&waiter->node);
		waiter->attached = false;
		waiter->resource = NULL;
		if(resource->authority.resource.type == DEVICE_V1_RESOURCE_IRQ)
			resource->irq_waiter_count--;
		else adapter.waiter_count--;
	}
	bool detached = !waiter->attached;
	synthetic_unlock(flags);
	return detached;
}

static int synthetic_manager_lookup(process_t *process, cap_handle_t handle,
		uint64_t rights, synthetic_device_manager_t **out_manager) {
	*out_manager = NULL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_SYNTHETIC_DEVICE_MANAGER, rights, &base);
	if(ret == 0) *out_manager = container_of(base,
		synthetic_device_manager_t, object);
	return ret;
}

static int synthetic_claim_lookup(process_t *process, cap_handle_t handle,
		uint64_t rights, synthetic_device_claim_t **out_claim) {
	*out_claim = NULL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_SYNTHETIC_DEVICE_CLAIM, rights, &base);
	if(ret == 0) *out_claim = container_of(base, synthetic_device_claim_t, object);
	return ret;
}

int device_authority_resource_lookup(process_t *process, cap_handle_t handle,
		uint64_t rights, synthetic_device_resource_t **out_resource) {
	*out_resource = NULL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_SYNTHETIC_DEVICE_RESOURCE, rights, &base);
	if(ret == 0) *out_resource = container_of(base,
		synthetic_device_resource_t, object);
	return ret;
}

int device_authority_irq_resource_lookup(process_t *process,
		cap_handle_t handle, uint64_t rights,
		synthetic_device_resource_t **out_resource) {
	*out_resource = NULL;
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_DEVICE_IRQ_RESOURCE, rights, &base);
	if(ret == 0) *out_resource = container_of(base,
		synthetic_device_resource_t, object);
	return ret;
}

static int synthetic_owner_lookup(process_t *process, cap_handle_t handle,
		process_t **out_owner, capability_authority_ref_t *out_authority) {
	*out_owner = NULL;
	*out_authority = (capability_authority_ref_t){0};
	int ret = capability_authority_ref_acquire(&process->capabilities, handle,
		out_authority);
	if(ret == 0) ret = process_capability_lookup(process, handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME,
		out_owner);
	if(ret == 0 && out_authority->object != &(*out_owner)->object) ret = -ESTALE;
	if(ret == 0) ret = capability_authority_validate_frozen(
		&process->capabilities, handle, out_authority);
	if(ret != 0) {
		if(*out_owner) kobject_put(&(*out_owner)->object);
		*out_owner = NULL;
		capability_authority_ref_release(out_authority);
	}
	return ret;
}

#ifdef ZERO_HOST_TEST
int synthetic_device_test_owner_lookup(process_t *process, cap_handle_t handle) {
	process_t *owner = NULL;
	capability_authority_ref_t authority = {0};
	int ret = synthetic_owner_lookup(process, handle, &owner, &authority);
	if(owner) kobject_put(&owner->object);
	capability_authority_ref_release(&authority);
	return ret;
}

int synthetic_device_test_bind_manager(process_t *process,
		cap_handle_t manager, cap_handle_t claim_handle) {
	capability_authority_ref_t authority = {0};
	int ret = capability_authority_ref_acquire(&process->capabilities, manager,
		&authority);
	synthetic_device_claim_t *claim = NULL;
	if(ret == 0) ret = synthetic_claim_lookup(process, claim_handle,
		CAP_RIGHT_SYNTHETIC_CLAIM_REVOKE, &claim);
	if(ret == 0) ret = capability_dependency_attach(&process->capabilities,
		manager, &authority, synthetic_device_manager_detached, claim,
		&claim->manager_dependency);
	if(claim) kobject_put(&claim->object);
	capability_authority_ref_release(&authority);
	return ret;
}

int synthetic_device_test_irq_fire(void) {
	if(!adapter.active_claims[1] || !adapter.active_claims[1]->irq_resource)
		return -ENOENT;
	struct intr_regs_frame frame = {0};
	return synthetic_irq_dispatch(&frame,
		adapter.active_claims[1]->irq_resource) == &frame ? 0 : -EIO;
}
#endif

int device_authority_snapshot_syscall(process_t *process, cap_handle_t manager,
		uintptr_t user_descriptor) {
	syscall_synthetic_device_snapshot_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_SYNTHETIC_DEVICE_SNAPSHOT_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0) return -EINVAL;
	synthetic_device_manager_t *authority = NULL;
	ret = synthetic_manager_lookup(process, manager,
		CAP_RIGHT_SYNTHETIC_MANAGER_SNAPSHOT, &authority);
	if(ret == 0) {
		irq_flags_t flags = synthetic_lock();
		if(descriptor.device_index >= adapter.core.snapshot.device_count) {
			synthetic_unlock(flags);
			kobject_put(&authority->object);
			return -ENOENT;
		}
		const device_v1_snapshot_device_t *device =
			&adapter.core.snapshot.devices[descriptor.device_index];
		if(descriptor.resource_index >= device->resource_count) {
			synthetic_unlock(flags);
			kobject_put(&authority->object);
			return -ENOENT;
		}
		const device_v1_resource_descriptor_t *resource =
			&device->resources[descriptor.resource_index];
		descriptor.snapshot_epoch = adapter.core.snapshot.epoch;
		descriptor.device_count = adapter.core.snapshot.device_count;
		memcpy(&descriptor.device_identity, &device->identity,
			sizeof(descriptor.device_identity));
		descriptor.device_generation = device->generation;
		descriptor.resource_identity = resource->identity;
		descriptor.resource_length = resource->length;
		descriptor.resource_base = resource->type == DEVICE_V1_RESOURCE_IRQ
			? 0 : resource->base;
		descriptor.resource_type = resource->type;
		descriptor.resource_rights = resource->rights;
		descriptor.resource_count = device->resource_count;
		synthetic_unlock(flags);
	}
	if(authority) kobject_put(&authority->object);
	if(ret != 0) return ret;
	return copy_to_user((void *)user_descriptor, &descriptor, sizeof(descriptor));
}

int device_authority_propose_syscall(process_t *process, cap_handle_t manager,
		uintptr_t user_descriptor) {
	syscall_synthetic_device_propose_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_SYNTHETIC_DEVICE_PROPOSE_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	synthetic_device_manager_t *authority = NULL;
	ret = synthetic_manager_lookup(process, manager,
		CAP_RIGHT_SYNTHETIC_MANAGER_PROPOSE, &authority);
	capability_authority_ref_t authority_ref = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		manager, &authority_ref);
	process_t *owner = NULL;
	capability_authority_ref_t owner_ref = {0};
	if(ret == 0) ret = synthetic_owner_lookup(process, descriptor.owner_process,
		&owner, &owner_ref);
	device_v1_claim_proposal_t proposal = {0};
	device_v1_identity_t identity;
	memcpy(&identity, &descriptor.device_identity, sizeof(identity));
	if(ret == 0) {
		irq_flags_t flags = synthetic_lock();
		if(adapter_device_index(&identity) < 0) ret = -ENOENT;
		synthetic_unlock(flags);
	}
	if(ret == 0) ret = device_authority_claim_propose(owner,
		&identity, authority_ref.incarnation, clocksource_ns(), descriptor.expiry_ns,
		&proposal);
	synthetic_device_proposal_t *proposal_object = NULL;
	cap_handle_t proposal_handle = CAP_HANDLE_INVALID;
	if(ret == 0) {
		uint8_t proposal_slot;
		proposal_object = synthetic_pool_take(proposal_pool,
			sizeof(*proposal_object), proposal_pool_used,
			SYNTHETIC_PROPOSAL_POOL_CAPACITY, &proposal_slot);
		if(!proposal_object) {
			irq_flags_t flags = synthetic_lock();
			(void)device_v1_claim_cancel(&adapter.core, &proposal,
				authority_ref.incarnation);
			synthetic_unlock(flags);
			ret = -ENOMEM;
		} else proposal_object->pool_slot = proposal_slot;
	}
	if(ret == 0) {
		uint8_t proposal_slot = proposal_object->pool_slot;
		memset(proposal_object, 0, sizeof(*proposal_object));
		proposal_object->pool_slot = proposal_slot;
		kobject_init(&proposal_object->object,
			KOBJECT_TYPE_SYNTHETIC_DEVICE_PROPOSAL,
			synthetic_device_proposal_release);
		proposal_object->proposal = proposal;
		proposal_object->manager_authority = authority_ref.incarnation;
		ret = capability_install(&process->capabilities, &proposal_object->object,
			CAP_RIGHT_CLOSE, 0, &proposal_handle);
	}
	if(ret == 0) {
		descriptor.proposal_handle = proposal_handle;
		memcpy(&descriptor.proposal, &proposal, sizeof(descriptor.proposal));
		descriptor.proposal.token_low = 0;
		descriptor.proposal.token_high = 0;
	}
	if(proposal_object) kobject_put(&proposal_object->object);
	if(owner) kobject_put(&owner->object);
	capability_authority_ref_release(&owner_ref);
	capability_authority_ref_release(&authority_ref);
	if(authority) kobject_put(&authority->object);
	if(ret == 0) {
		ret = copy_to_user((void *)user_descriptor, &descriptor,
			sizeof(descriptor));
		if(ret != 0) (void)capability_close(&process->capabilities,
			proposal_handle);
	}
	return ret;
}

static int64_t synthetic_device_accept_descriptor(process_t *process,
		cap_handle_t manager,
		const syscall_synthetic_device_accept_descriptor_t *descriptor) {
	if(!process || !descriptor || descriptor->reserved0 != 0) return -EINVAL;
	synthetic_device_manager_t *authority = NULL;
	int ret = synthetic_manager_lookup(process, manager,
		CAP_RIGHT_SYNTHETIC_MANAGER_ACCEPT, &authority);
	capability_authority_ref_t authority_ref = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		manager, &authority_ref);
	process_t *owner = NULL;
	capability_authority_ref_t owner_ref = {0};
	if(ret == 0) ret = synthetic_owner_lookup(process, descriptor->owner_process,
		&owner, &owner_ref);
	synthetic_device_proposal_t *proposal_object = NULL;
	kobject_t *proposal_base = NULL;
	capability_authority_ref_t proposal_ref = {0};
	if(ret == 0) ret = capability_lookup(&process->capabilities,
		descriptor->proposal_handle, KOBJECT_TYPE_SYNTHETIC_DEVICE_PROPOSAL,
		CAP_RIGHT_CLOSE, &proposal_base);
	if(ret == 0) proposal_object = container_of(proposal_base,
		synthetic_device_proposal_t, object);
	if(ret == 0 && proposal_object->manager_authority
			!= authority_ref.incarnation) ret = -EKEYREVOKED;
	if(ret == 0 && proposal_object->proposal.owner_identity
			!= owner->address_space.identity) ret = -ESTALE;
	if(ret == 0) ret = capability_authority_validate_frozen(
		&process->capabilities, descriptor->owner_process, &owner_ref);
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		descriptor->proposal_handle, &proposal_ref);
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(ret == 0 && backend->accept_interleave)
		backend->accept_interleave(process, descriptor->proposal_handle, false);
#endif
#ifdef QEMU_INTEGRATION_TEST
	if(ret == 0) qemu_test_synthetic_accept_hook(process,
		descriptor->proposal_handle, false);
#endif
	capability_detach_t proposal_detach = {0};
	if(ret == 0) ret = capability_consume(&process->capabilities,
		descriptor->proposal_handle, KOBJECT_TYPE_SYNTHETIC_DEVICE_PROPOSAL,
		CAP_RIGHT_CLOSE, &proposal_ref, &proposal_detach);
#ifdef ZERO_HOST_TEST
	if(ret == 0 && backend->accept_interleave)
		backend->accept_interleave(process, descriptor->proposal_handle, true);
#endif
#ifdef QEMU_INTEGRATION_TEST
	if(ret == 0) qemu_test_synthetic_accept_hook(process,
		descriptor->proposal_handle, true);
#endif
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0 && kobject_begin_close(&proposal_object->object) != 0)
		ret = -EPIPE;
	if(ret == 0) ret = device_authority_claim_accept(process, owner,
		&proposal_object->proposal,
		authority_ref.incarnation, clocksource_ns(), descriptor->rights,
		descriptor->capability_flags, &handle);
	synthetic_device_claim_t *claim = NULL;
	if(ret == 0) ret = synthetic_claim_lookup(process, handle,
		CAP_RIGHT_SYNTHETIC_CLAIM_REVOKE, &claim);
	if(ret == 0) ret = capability_dependency_attach(&process->capabilities,
		manager, &authority_ref, synthetic_device_manager_detached, claim,
		&claim->manager_dependency);
	if(ret != 0 && claim) {
		(void)device_authority_claim_revoke(claim);
		(void)capability_close(&process->capabilities, handle);
		handle = CAP_HANDLE_INVALID;
	}
	if(claim) kobject_put(&claim->object);
	if(ret != 0 && proposal_object) {
		irq_flags_t flags = synthetic_lock();
		device_v1_status_t cancel_status = device_v1_claim_cancel(&adapter.core,
			&proposal_object->proposal, proposal_object->manager_authority);
		synthetic_unlock(flags);
		if(cancel_status != DEVICE_V1_OK && cancel_status != DEVICE_V1_STALE)
			panic("synthetic device: consumed proposal cancel failed status=%u",
				cancel_status);
	}
	capability_detach_release(&proposal_detach);
	capability_authority_ref_release(&proposal_ref);
	if(proposal_base) kobject_put(proposal_base);
	if(owner) kobject_put(&owner->object);
	capability_authority_ref_release(&owner_ref);
	capability_authority_ref_release(&authority_ref);
	if(authority) kobject_put(&authority->object);
	return ret == 0 ? (int64_t)handle : ret;
}

int64_t device_authority_accept_syscall(process_t *process,
		cap_handle_t manager, uintptr_t user_descriptor) {
	syscall_synthetic_device_accept_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_SYNTHETIC_DEVICE_ACCEPT_DESCRIPTOR_V1_SIZE, 0);
	return ret == 0
		? synthetic_device_accept_descriptor(process, manager, &descriptor) : ret;
}

#if defined(ZERO_HOST_TEST) || defined(QEMU_INTEGRATION_TEST)
int64_t synthetic_device_test_accept_descriptor(process_t *process,
		cap_handle_t manager,
		const syscall_synthetic_device_accept_descriptor_t *descriptor) {
	return synthetic_device_accept_descriptor(process, manager, descriptor);
}

int synthetic_device_test_proposal_install(process_t *process,
		cap_handle_t manager, process_t *owner, uint64_t expiry_ns,
		cap_handle_t *out_handle) {
	if(!process || !owner || !out_handle) return -EINVAL;
	*out_handle = CAP_HANDLE_INVALID;
	synthetic_device_manager_t *authority = NULL;
	int ret = synthetic_manager_lookup(process, manager,
		CAP_RIGHT_SYNTHETIC_MANAGER_PROPOSE, &authority);
	capability_authority_ref_t authority_ref = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		manager, &authority_ref);
	device_v1_claim_proposal_t proposal = {0};
	if(ret == 0) ret = device_authority_claim_propose(owner, NULL,
		authority_ref.incarnation, 1, expiry_ns, &proposal);
	synthetic_device_proposal_t *proposal_object = NULL;
	if(ret == 0) {
		uint8_t slot;
		proposal_object = synthetic_pool_take(proposal_pool,
			sizeof(*proposal_object), proposal_pool_used,
			SYNTHETIC_PROPOSAL_POOL_CAPACITY, &slot);
		if(!proposal_object) ret = -ENOMEM;
		else {
			proposal_object->pool_slot = slot;
			kobject_init(&proposal_object->object,
				KOBJECT_TYPE_SYNTHETIC_DEVICE_PROPOSAL,
				synthetic_device_proposal_release);
			proposal_object->proposal = proposal;
			proposal_object->manager_authority = authority_ref.incarnation;
			ret = capability_install(&process->capabilities,
				&proposal_object->object, CAP_RIGHT_CLOSE, 0, out_handle);
		}
	}
	if(ret != 0 && !proposal_object && proposal.token_low) {
		irq_flags_t flags = synthetic_lock();
		(void)device_v1_claim_cancel(&adapter.core, &proposal,
			authority_ref.incarnation);
		synthetic_unlock(flags);
	}
	if(proposal_object) kobject_put(&proposal_object->object);
	capability_authority_ref_release(&authority_ref);
	if(authority) kobject_put(&authority->object);
	return ret;
}
#endif

int64_t device_resource_derive_syscall(process_t *process,
		cap_handle_t claim_handle, uintptr_t user_descriptor) {
	syscall_synthetic_device_resource_derive_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_SYNTHETIC_DEVICE_RESOURCE_DERIVE_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.reserved1 != 0) return -EINVAL;
	synthetic_device_claim_t *claim = NULL;
	ret = synthetic_claim_lookup(process, claim_handle,
		CAP_RIGHT_SYNTHETIC_CLAIM_DERIVE, &claim);
	device_v1_resource_authority_t request = {0};
	memcpy(&request.device_identity, &descriptor.device_identity,
		sizeof(request.device_identity));
	request.resource.identity = descriptor.resource_identity;
	request.resource.base = descriptor.offset;
	request.resource.length = descriptor.length;
	request.resource.rights = descriptor.resource_rights;
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0) ret = device_resource_derive(process, claim, &request,
		descriptor.rights, descriptor.capability_flags, &handle);
	if(claim) kobject_put(&claim->object);
	return ret == 0 ? (int64_t)handle : ret;
}

int synthetic_device_read_syscall(process_t *process, cap_handle_t handle,
		uintptr_t user_descriptor) {
	syscall_synthetic_device_register_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_SYNTHETIC_DEVICE_REGISTER_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0) return -EINVAL;
	synthetic_device_resource_t *resource = NULL;
	ret = device_authority_resource_lookup(process, handle,
		CAP_RIGHT_SYNTHETIC_READ,
		&resource);
	if(ret == 0) ret = synthetic_device_read(resource, process, &descriptor.value,
		&descriptor.notification_sequence);
	if(resource) kobject_put(&resource->object);
	if(ret == 0) ret = copy_to_user((void *)user_descriptor, &descriptor,
		sizeof(descriptor));
	return ret;
}

int synthetic_device_write_syscall(process_t *process, cap_handle_t handle,
		uintptr_t user_descriptor) {
	syscall_synthetic_device_register_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_SYNTHETIC_DEVICE_REGISTER_DESCRIPTOR_V1_SIZE, 0);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.notification_sequence != 0)
		return -EINVAL;
	synthetic_device_resource_t *resource = NULL;
	ret = device_authority_resource_lookup(process, handle,
		CAP_RIGHT_SYNTHETIC_WRITE,
		&resource);
	if(ret == 0) ret = synthetic_device_write(resource, process, descriptor.value);
	if(resource) kobject_put(&resource->object);
	return ret;
}

typedef struct synthetic_device_syscall_wait {
	wait_operation_t operation;
	synthetic_device_waiter_t source;
	deadline_node_t deadline;
	capability_dependency_t dependency;
	wait_operation_participant_t source_participant;
	wait_operation_participant_t deadline_participant;
	wait_operation_participant_t dependency_participant;
	wait_operation_participant_t token_participant;
	synthetic_device_resource_t *resource;
	capability_authority_ref_t authority;
	wait_token_object_t *token;
	uint64_t deadline_generation;
	volatile int32_t dependency_error;
	bool deadline_charged;
} synthetic_device_syscall_wait_t;

static void synthetic_wait_source_detach(
		wait_operation_participant_t *participant) {
	synthetic_device_syscall_wait_t *wait = container_of(participant,
		synthetic_device_syscall_wait_t, source_participant);
	if(synthetic_device_waiter_try_detach(&wait->source))
		(void)wait_operation_participant_settle(participant);
}

static void synthetic_wait_deadline_detach(
		wait_operation_participant_t *participant) {
	synthetic_device_syscall_wait_t *wait = container_of(participant,
		synthetic_device_syscall_wait_t, deadline_participant);
	if(deadline_try_detach(&wait->deadline, wait->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void synthetic_wait_dependency_detach(
		wait_operation_participant_t *participant) {
	synthetic_device_syscall_wait_t *wait = container_of(participant,
		synthetic_device_syscall_wait_t, dependency_participant);
	if(capability_dependency_try_detach(&wait->dependency))
		(void)wait_operation_participant_settle(participant);
}

static void synthetic_wait_token_detach(
		wait_operation_participant_t *participant) {
	synthetic_device_syscall_wait_t *wait = container_of(participant,
		synthetic_device_syscall_wait_t, token_participant);
	if(wait_token_unlink_operation(&wait->token->token, &wait->operation))
		(void)wait_operation_participant_settle(participant);
}

static void synthetic_wait_operation_release(wait_operation_t *operation) {
	synthetic_device_syscall_wait_t *wait = container_of(operation,
		synthetic_device_syscall_wait_t, operation);
	if(wait->deadline_charged) {
		if(resource_account_debit(operation->account, RESOURCE_DEADLINES, 1) != 0)
			panic("synthetic device: deadline charge mismatch");
		wait->deadline_charged = false;
	}
	if(wait->token) wait_token_object_put(wait->token);
	capability_authority_ref_release(&wait->authority);
	if(wait->resource) kobject_put(&wait->resource->object);
}

static void synthetic_dependency_wake(void *context, int error) {
	synthetic_device_syscall_wait_t *wait = context;
	atomic_store(&wait->dependency_error, error, ATOMIC_RELEASE);
	if(wait_operation_complete(&wait->operation, WAIT_RESULT_REVOKED, error))
		(void)sched_wait_operation_wake(&wait->operation);
}

static void synthetic_deadline_expire(void *context, uint64_t generation) {
	synthetic_device_syscall_wait_t *wait = context;
	if(wait->deadline_generation == generation
			&& wait_operation_complete(&wait->operation, WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(&wait->operation);
}

static int synthetic_wait_once(process_t *process,
		synthetic_device_resource_t **resource_owner, cap_handle_t handle,
		capability_authority_ref_t *authority_owner, uint64_t deadline_ns,
		wait_token_object_t **token_owner) {
	synthetic_device_resource_t *resource = *resource_owner;
	capability_authority_ref_t authority = *authority_owner;
	wait_token_object_t *token = *token_owner;
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(process->resource_account,
		sizeof(synthetic_device_syscall_wait_t), synthetic_wait_operation_release,
		&base);
	if(ret != 0) return ret;
	synthetic_device_syscall_wait_t *wait = container_of(base,
		synthetic_device_syscall_wait_t, operation);
	synthetic_device_waiter_init(&wait->source);
	deadline_node_init(&wait->deadline);
	capability_dependency_init(&wait->dependency);
	wait->resource = resource;
	wait->authority = authority;
	wait->token = token;
	*resource_owner = NULL;
	*authority_owner = (capability_authority_ref_t){0};
	*token_owner = NULL;
	if(deadline_ns != UINT64_MAX) {
		ret = resource_account_charge(base->account, RESOURCE_DEADLINES, 1);
		if(ret != 0) goto fail;
		wait->deadline_charged = true;
	}
	ret = sched_wait_operation_install_current(base);
	if(ret != 0) goto fail;
	ret = wait_operation_participant_attach(base, &wait->dependency_participant,
		synthetic_wait_dependency_detach);
	if(ret != 0) goto abandon;
	ret = capability_dependency_attach(&process->capabilities, handle, &authority,
		synthetic_dependency_wake, wait, &wait->dependency);
	if(ret != 0) {
		(void)wait_operation_participant_settle(&wait->dependency_participant);
		goto abandon;
	}
	ret = wait_operation_participant_attach(base, &wait->source_participant,
		synthetic_wait_source_detach);
	if(ret != 0) goto abandon;
	ret = synthetic_device_waiter_attach(resource, process, &wait->source, base,
		&wait->source_participant);
	if(ret != 0) {
		(void)wait_operation_participant_settle(&wait->source_participant);
		goto abandon;
	}
	if(token) {
		ret = wait_operation_participant_attach(base, &wait->token_participant,
			synthetic_wait_token_detach);
		if(ret != 0) goto abandon;
		ret = wait_token_link_operation(&token->token, base);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->token_participant);
			goto abandon;
		}
	}
	if(deadline_ns != UINT64_MAX) {
		wait->deadline_generation = 1;
		ret = wait_operation_participant_attach(base,
			&wait->deadline_participant, synthetic_wait_deadline_detach);
		if(ret != 0) goto abandon;
		ret = deadline_attach(&wait->deadline, deadline_ns,
			wait->deadline_generation, synthetic_deadline_expire, wait);
		if(ret != 0) {
			(void)wait_operation_participant_settle(&wait->deadline_participant);
			goto abandon;
		}
	}
	if(sched_wait_operation_block_current(base)) sched_yield();
	int32_t detail = 0;
	wait_result_t result = sched_wait_operation_finish_current(base, &detail);
	*resource_owner = wait->resource;
	wait->resource = NULL;
	*authority_owner = wait->authority;
	wait->authority = (capability_authority_ref_t){0};
	*token_owner = wait->token;
	wait->token = NULL;
	sched_wait_operation_frame_complete(base);
	if(result == WAIT_RESULT_CONDITION) return 0;
	if(result == WAIT_RESULT_TIMEOUT) return -ETIMEDOUT;
	if(result == WAIT_RESULT_REVOKED) return detail ? detail : -EKEYREVOKED;
	if(result == WAIT_RESULT_CLOSED) return -EKEYREVOKED;
	return -ECANCELED;

abandon:
	(void)sched_wait_operation_abandon(base);
fail:
	wait_operation_put(base);
	return ret == 1 ? 0 : ret;
}

int synthetic_device_wait_syscall(process_t *process, cap_handle_t handle,
		uintptr_t user_descriptor) {
	syscall_synthetic_device_wait_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_SYNTHETIC_DEVICE_WAIT_DESCRIPTOR_V1_SIZE,
		SYSCALL_SYNTHETIC_DEVICE_WAIT_NONBLOCK);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.reserved1 != 0) return -EINVAL;
	bool nonblocking = descriptor.flags & SYSCALL_SYNTHETIC_DEVICE_WAIT_NONBLOCK;
	if(nonblocking && (descriptor.deadline_ns != 0 || descriptor.wait_token != 0))
		return -EINVAL;
	synthetic_device_resource_t *resource = NULL;
	ret = device_authority_resource_lookup(process, handle,
		CAP_RIGHT_SYNTHETIC_WAIT,
		&resource);
	capability_authority_ref_t authority = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		handle, &authority);
	wait_token_object_t *token = NULL;
	while(ret == 0) {
		ret = synthetic_device_notification_probe(resource, process,
			&descriptor.notification_sequence);
		if(ret != -EAGAIN) break;
		if(nonblocking) break;
		if(descriptor.deadline_ns != UINT64_MAX
				&& clocksource_ns() >= descriptor.deadline_ns) {
			ret = -ETIMEDOUT;
			break;
		}
		if(!token && descriptor.wait_token != 0) {
			ret = wait_token_capability_bind(process, descriptor.wait_token, &token);
			if(ret != 0) break;
		}
		ret = synthetic_wait_once(process, &resource, handle, &authority,
			descriptor.deadline_ns, &token);
	}
	if(ret == 0) ret = capability_authority_validate_frozen(
		&process->capabilities, handle, &authority);
	if(ret == 0) ret = copy_to_user((void *)user_descriptor, &descriptor,
		sizeof(descriptor));
	if(token) {
		wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
			: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
			: (ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
				? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED;
		(void)wait_token_object_finish(token, result);
		wait_token_object_put(token);
	}
	capability_authority_ref_release(&authority);
	if(resource) kobject_put(&resource->object);
	return ret;
}

int synthetic_device_ack_syscall(process_t *process, cap_handle_t handle,
		uint64_t sequence) {
	synthetic_device_resource_t *resource = NULL;
	int ret = device_authority_resource_lookup(process, handle,
		CAP_RIGHT_SYNTHETIC_ACK, &resource);
	if(ret == 0) ret = synthetic_device_ack(resource, process, sequence);
	if(resource) kobject_put(&resource->object);
	return ret;
}

int device_irq_wait_syscall(process_t *process, cap_handle_t handle,
		uintptr_t user_descriptor) {
	syscall_device_irq_wait_descriptor_t descriptor;
	int ret = syscall_descriptor_copy_fixed(user_descriptor, &descriptor,
		SYSCALL_DEVICE_IRQ_WAIT_DESCRIPTOR_V1_SIZE,
		SYSCALL_DEVICE_IRQ_WAIT_NONBLOCK);
	if(ret != 0) return ret;
	if(descriptor.reserved0 != 0 || descriptor.reserved1 != 0) return -EINVAL;
	bool nonblocking = descriptor.flags & SYSCALL_DEVICE_IRQ_WAIT_NONBLOCK;
	if(nonblocking && (descriptor.deadline_ns != 0 || descriptor.wait_token != 0))
		return -EINVAL;
	synthetic_device_resource_t *resource = NULL;
	ret = device_authority_irq_resource_lookup(process, handle,
		CAP_RIGHT_DEVICE_IRQ_WAIT, &resource);
	capability_authority_ref_t authority = {0};
	if(ret == 0) ret = capability_authority_ref_acquire(&process->capabilities,
		handle, &authority);
	wait_token_object_t *token = NULL;
	while(ret == 0) {
		ret = device_irq_probe(resource, process, &descriptor.sequence);
		if(ret != -EAGAIN) break;
		if(nonblocking) break;
		if(descriptor.deadline_ns != UINT64_MAX
				&& clocksource_ns() >= descriptor.deadline_ns) {
			ret = -ETIMEDOUT;
			break;
		}
		if(!token && descriptor.wait_token != 0) {
			ret = wait_token_capability_bind(process, descriptor.wait_token, &token);
			if(ret != 0) break;
		}
		ret = synthetic_wait_once(process, &resource, handle, &authority,
			descriptor.deadline_ns, &token);
	}
	if(ret == 0) ret = capability_authority_validate_frozen(
		&process->capabilities, handle, &authority);
	if(ret == 0) ret = copy_to_user((void *)user_descriptor, &descriptor,
		sizeof(descriptor));
	if(token) {
		wait_result_t result = ret == 0 ? WAIT_RESULT_CONDITION
			: ret == -ETIMEDOUT ? WAIT_RESULT_TIMEOUT
			: (ret == -EBADF || ret == -ESTALE || ret == -EKEYREVOKED)
				? WAIT_RESULT_REVOKED : WAIT_RESULT_CANCELED;
		(void)wait_token_object_finish(token, result);
		wait_token_object_put(token);
	}
	capability_authority_ref_release(&authority);
	if(resource) kobject_put(&resource->object);
	return ret;
}

int device_authority_revoke_syscall(process_t *process,
		cap_handle_t claim_handle) {
	synthetic_device_claim_t *claim = NULL;
	int ret = synthetic_claim_lookup(process, claim_handle,
		CAP_RIGHT_SYNTHETIC_CLAIM_REVOKE, &claim);
	if(ret == 0) ret = device_authority_claim_revoke(claim);
	if(claim) kobject_put(&claim->object);
	return ret;
}

#ifdef ZERO_HOST_TEST
int synthetic_device_test_advance_mmio_publication(uint64_t generation) {
	return synthetic_publish_mmio_fixture(generation);
}

void synthetic_device_test_reset(void) {
	device_authority_init();
	irq_flags_t flags = synthetic_lock();
	for(uint32_t i = 0; i < ADAPTER_DEVICE_COUNT; i++)
		if(adapter.active_claims[i])
			panic("synthetic device: reset with live authority");
	if(adapter.waiter_count)
		panic("synthetic device: reset with live authority");
	physical_resource_registry_test_reset();
	if(synthetic_publish_mmio_fixture(1) != 0)
		panic("synthetic device: test MMIO fixture publication failed");
	device_v1_core_init(&adapter.core,
		synthetic_token_seed(UINT64_C(0x53594e54484c4f57)),
		synthetic_token_seed(UINT64_C(0x53594e5448484947)));
	if(device_v1_snapshot_replace(&adapter.core, &synthetic_snapshot)
			!= DEVICE_V1_OK)
		panic("synthetic device: test snapshot rejected");
	adapter.value = 0;
	adapter.notification_sequence = 0;
	adapter.acknowledged_sequence = 0;
	synthetic_unlock(flags);
}
#endif
