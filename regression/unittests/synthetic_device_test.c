#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <kernel/process.h>
#include <kernel/synthetic_device.h>
#include <kernel/external_vector.h>
#include <kernel/wait_operation.h>

#include "test.h"

typedef struct synthetic_test_process {
	process_t process;
	resource_account_t account;
	uint32_t releases;
} synthetic_test_process_t;

typedef struct synthetic_wake_record {
	wait_operation_t operation;
	wait_operation_participant_t participant;
} synthetic_wake_record_t;

static pthread_mutex_t synthetic_mutex = PTHREAD_MUTEX_INITIALIZER;
static uint64_t next_process_identity = 100;
static size_t synthetic_live_allocations;
static uint16_t synthetic_pio_port;
static uint32_t synthetic_pio_width;
static uint32_t synthetic_pio_value;
typedef struct synthetic_pio_operation {
	bool write;
	uint16_t port;
	uint32_t value;
} synthetic_pio_operation_t;
static synthetic_pio_operation_t synthetic_pio_operations[16];
static size_t synthetic_pio_operation_count;
static uint32_t synthetic_mmio_maps;
static uint32_t synthetic_mmio_unmaps;
static uintptr_t synthetic_mmio_last_paddr;
static bool synthetic_mmio_last_writable;
static synthetic_device_claim_t *synthetic_mmio_map_revoke_claim;
static int synthetic_mmio_map_revoke_result;
static uint32_t synthetic_cleanup_fail_stage;
static uint32_t synthetic_cleanup_stage_calls[7];
static intr_handler_t synthetic_irq_handler;
static void *synthetic_irq_data;
static uint8_t synthetic_irq_vector;
static bool synthetic_irq_registered;
static bool synthetic_irq_masked;
static int synthetic_irq_register_fail_once;
static int synthetic_irq_unregister_fail_once;
static uint32_t synthetic_irq_unregister_calls;
static int synthetic_irq_mask_fail_once;
static int synthetic_irq_unmask_fail_once;
static uint8_t synthetic_irq_events[256];
static size_t synthetic_irq_event_count;
static synthetic_device_claim_t *synthetic_irq_unmask_revoke_claim;
static int synthetic_irq_unmask_revoke_result;
static process_t *synthetic_retried_process;
static uint32_t synthetic_process_retries;
static uint32_t synthetic_accept_interleave_mode;
static int synthetic_accept_interleave_close;
static synthetic_device_claim_t *synthetic_irq_registered_revoke_claim;
static int synthetic_irq_registered_revoke_result;
typedef enum synthetic_pio_interleave_mode {
	SYNTHETIC_PIO_INTERLEAVE_NONE,
	SYNTHETIC_PIO_INTERLEAVE_REVOKE,
	SYNTHETIC_PIO_INTERLEAVE_TWO_OPERATIONS,
	SYNTHETIC_PIO_INTERLEAVE_OWNER_DEATH,
	SYNTHETIC_PIO_INTERLEAVE_MANAGER_DETACH,
	SYNTHETIC_PIO_INTERLEAVE_CAP_CLOSE,
} synthetic_pio_interleave_mode_t;
static synthetic_pio_interleave_mode_t synthetic_pio_interleave_mode;
static process_t *synthetic_pio_interleave_process;
static synthetic_device_claim_t *synthetic_pio_interleave_claim;
static cap_handle_t synthetic_pio_interleave_resource;
static cap_handle_t synthetic_pio_interleave_manager;
static int synthetic_pio_interleave_result;
static int synthetic_pio_interleave_new_operation;
static uint32_t synthetic_pio_interleave_depth;

extern void *capability_host_allocate(size_t size);
extern void capability_host_free(void *allocation);
extern void capability_host_lock(void);
extern void capability_host_unlock(void);

static void *synthetic_allocate_test(size_t size) {
	void *allocation = malloc(size);
	if(allocation) synthetic_live_allocations++;
	return allocation;
}

static void synthetic_free_test(void *allocation) {
	if(!allocation) return;
	if(synthetic_live_allocations == 0) abort();
	synthetic_live_allocations--;
	free(allocation);
}

static void synthetic_lock_test(void) {
	if(pthread_mutex_lock(&synthetic_mutex) != 0) abort();
}

static void synthetic_unlock_test(void) {
	if(pthread_mutex_unlock(&synthetic_mutex) != 0) abort();
}

static void synthetic_process_release(kobject_t *base) {
	synthetic_test_process_t *owner = container_of(base,
		synthetic_test_process_t, process.object);
	owner->releases++;
}

static void synthetic_process_retry(kobject_t *base) {
	synthetic_retried_process = container_of(base, process_t, object);
	synthetic_process_retries++;
	process_state_store(synthetic_retried_process, PROCESS_DEAD);
}

static void synthetic_account_release(resource_account_t *account) {
	(void)account;
}

static void synthetic_process_init(synthetic_test_process_t *owner) {
	memset(owner, 0, sizeof(*owner));
	kobject_init(&owner->process.object, KOBJECT_TYPE_PROCESS,
		synthetic_process_release);
	lifetime_anchor_init(&owner->process.lifetime_anchor,
		&owner->process.object);
	ranked_spinlock_init(&owner->process.state_lock, LOCK_RANK_PROCESS_STATE,
		"test.process.state");
	ranked_spinlock_init(&owner->process.address_space.lifecycle_lock,
		LOCK_RANK_ADDRESS_SPACE_LIFECYCLE, "test.address_space.lifecycle");
	ranked_spinlock_init(&owner->process.address_space.page_table_lock,
		LOCK_RANK_ADDRESS_SPACE, "test.address_space.page_table");
	ranked_spinlock_init(&owner->process.address_space.futex_range_lock,
		LOCK_RANK_FUTEX_RANGE, "test.address_space.futex_range");
	list_init(&owner->process.address_space.mappings);
	list_init(&owner->process.address_space.futex_waiters);
	owner->process.address_space.owner = &owner->process;
	atomic_store(&owner->process.address_space.state, ADDRESS_SPACE_ACTIVE,
		ATOMIC_RELAXED);
	owner->process.address_space.identity = next_process_identity++;
	process_state_store(&owner->process, PROCESS_ACTIVE);
	uint64_t quotas[RESOURCE_CATEGORY_COUNT];
	for(size_t i = 0; i < RESOURCE_CATEGORY_COUNT; i++) quotas[i] = UINT64_MAX;
	if(resource_account_init(&owner->account, quotas, RESOURCE_CATEGORY_COUNT,
			synthetic_account_release) != 0)
		abort();
	owner->process.resource_account = &owner->account;
	capability_table_init(&owner->process.capabilities, 16);
}

static int synthetic_mmio_map_test(address_space_t *address_space,
		uintptr_t vaddr, uintptr_t paddr, size_t length, bool writable) {
	(void)address_space;
	if(vaddr != UINT64_C(0x400000) || length != MEM_4K) return -EINVAL;
	synthetic_mmio_maps++;
	synthetic_mmio_last_paddr = paddr;
	synthetic_mmio_last_writable = writable;
	if(synthetic_mmio_map_revoke_claim) {
		synthetic_device_claim_t *claim = synthetic_mmio_map_revoke_claim;
		synthetic_mmio_map_revoke_claim = NULL;
		synthetic_mmio_map_revoke_result = device_authority_claim_revoke(claim);
	}
	return 0;
}

static int synthetic_pio_read_test(uint16_t port, uint32_t width,
		uint32_t *out_value) {
	if(!out_value) return -EINVAL;
	if(synthetic_pio_operation_count < TEST_ARRAY_SIZE(synthetic_pio_operations))
		synthetic_pio_operations[synthetic_pio_operation_count++] =
			(synthetic_pio_operation_t){.port = port};
	synthetic_pio_port = port;
	synthetic_pio_width = width;
	*out_value = synthetic_pio_value;
	return 0;
}

static int synthetic_pio_write_test(uint16_t port, uint32_t width,
		uint32_t value) {
	if(synthetic_pio_operation_count < TEST_ARRAY_SIZE(synthetic_pio_operations))
		synthetic_pio_operations[synthetic_pio_operation_count++] =
			(synthetic_pio_operation_t){.write = true, .port = port,
				.value = value};
	synthetic_pio_port = port;
	synthetic_pio_width = width;
	synthetic_pio_value = value;
	return 0;
}

static void synthetic_pio_operation_test(bool write) {
	if(pthread_mutex_trylock(&synthetic_mutex) != 0) abort();
	if(pthread_mutex_unlock(&synthetic_mutex) != 0) abort();
	if(synthetic_pio_interleave_mode == SYNTHETIC_PIO_INTERLEAVE_NONE) return;
	synthetic_pio_interleave_depth++;
	switch(synthetic_pio_interleave_mode) {
		case SYNTHETIC_PIO_INTERLEAVE_REVOKE:
			synthetic_pio_interleave_mode = SYNTHETIC_PIO_INTERLEAVE_NONE;
			synthetic_pio_interleave_result = device_authority_claim_revoke(
				synthetic_pio_interleave_claim);
			synthetic_pio_interleave_new_operation = (int)device_pio_read_syscall(
				synthetic_pio_interleave_process,
				synthetic_pio_interleave_resource, 0, 1);
			break;
		case SYNTHETIC_PIO_INTERLEAVE_TWO_OPERATIONS:
			if(write) abort();
			synthetic_pio_interleave_mode = SYNTHETIC_PIO_INTERLEAVE_REVOKE;
			synthetic_pio_interleave_result = device_pio_write_syscall(
				synthetic_pio_interleave_process,
				synthetic_pio_interleave_resource, 0, 1, 0x5a);
			break;
		case SYNTHETIC_PIO_INTERLEAVE_OWNER_DEATH:
			synthetic_pio_interleave_mode = SYNTHETIC_PIO_INTERLEAVE_NONE;
			process_state_store(synthetic_pio_interleave_process, PROCESS_DYING);
			if(!lifetime_anchor_seal(
					&synthetic_pio_interleave_process->lifetime_anchor)) abort();
			synthetic_pio_interleave_result = (int)lifetime_anchor_publish_death(
				&synthetic_pio_interleave_process->lifetime_anchor);
			break;
		case SYNTHETIC_PIO_INTERLEAVE_MANAGER_DETACH:
			synthetic_pio_interleave_mode = SYNTHETIC_PIO_INTERLEAVE_NONE;
			synthetic_pio_interleave_result = capability_close(
				&synthetic_pio_interleave_process->capabilities,
				synthetic_pio_interleave_manager);
			break;
		case SYNTHETIC_PIO_INTERLEAVE_CAP_CLOSE:
			synthetic_pio_interleave_mode = SYNTHETIC_PIO_INTERLEAVE_NONE;
			synthetic_pio_interleave_result = capability_close(
				&synthetic_pio_interleave_process->capabilities,
				synthetic_pio_interleave_resource);
			break;
		case SYNTHETIC_PIO_INTERLEAVE_NONE:
			break;
	}
	synthetic_pio_interleave_depth--;
}

static int synthetic_mmio_unmap_test(address_space_t *address_space,
		uintptr_t vaddr, size_t length) {
	(void)address_space;
	if(vaddr != UINT64_C(0x400000) || length != MEM_4K) return -EINVAL;
	synthetic_mmio_unmaps++;
	return 0;
}

static int synthetic_cleanup_stage_test(uint32_t stage) {
	if(stage >= sizeof(synthetic_cleanup_stage_calls)
			/ sizeof(synthetic_cleanup_stage_calls[0])) return -EINVAL;
	synthetic_cleanup_stage_calls[stage]++;
	if(synthetic_cleanup_fail_stage == stage) {
		synthetic_cleanup_fail_stage = 0;
		return -EIO;
	}
	return 0;
}

static int synthetic_irq_route_test(uint8_t isa_irq, uintptr_t *ctrl_data,
		uint32_t *gsi) {
	if(isa_irq != 3 || !ctrl_data || !gsi) return -EINVAL;
	*ctrl_data = 3;
	*gsi = 3;
	return 0;
}

static int synthetic_irq_register_test(uint8_t vector, intr_handler_t handler,
		void *data, struct irq_controller *controller, uintptr_t ctrl_data) {
	(void)controller;
	synthetic_irq_events[synthetic_irq_event_count++] = 1;
	if(synthetic_irq_register_fail_once) {
		int error = synthetic_irq_register_fail_once;
		synthetic_irq_register_fail_once = 0;
		return error;
	}
	if(!handler || ctrl_data != 3 || synthetic_irq_registered) return -EINVAL;
	synthetic_irq_vector = vector;
	synthetic_irq_handler = handler;
	synthetic_irq_data = data;
	synthetic_irq_registered = true;
	synthetic_irq_masked = true;
	return 0;
}

static int synthetic_irq_unregister_test(uint8_t vector,
		intr_handler_t handler, void *data) {
	synthetic_irq_unregister_calls++;
	synthetic_irq_events[synthetic_irq_event_count++] = 2;
	if(synthetic_irq_unregister_fail_once) {
		int error = synthetic_irq_unregister_fail_once;
		synthetic_irq_unregister_fail_once = 0;
		return error;
	}
	if(!synthetic_irq_registered || vector != synthetic_irq_vector
			|| handler != synthetic_irq_handler || data != synthetic_irq_data)
		return -ENOENT;
	synthetic_irq_registered = false;
	synthetic_irq_handler = NULL;
	synthetic_irq_data = NULL;
	return 0;
}

static void synthetic_irq_registered_test(void *authority) {
	synthetic_device_claim_t *claim = authority;
	if(claim != synthetic_irq_registered_revoke_claim) return;
	synthetic_irq_registered_revoke_claim = NULL;
	synthetic_irq_registered_revoke_result = device_authority_claim_revoke(claim);
}

static int synthetic_irq_mask_test(uint8_t vector, intr_handler_t handler,
		void *data) {
	synthetic_irq_events[synthetic_irq_event_count++] = 3;
	if(synthetic_irq_mask_fail_once) {
		int error = synthetic_irq_mask_fail_once;
		synthetic_irq_mask_fail_once = 0;
		return error;
	}
	if(!synthetic_irq_registered || vector != synthetic_irq_vector
			|| handler != synthetic_irq_handler || data != synthetic_irq_data)
		return -ENOENT;
	synthetic_irq_masked = true;
	return 0;
}

static int synthetic_irq_unmask_test(uint8_t vector, intr_handler_t handler,
		void *data) {
	synthetic_irq_events[synthetic_irq_event_count++] = 4;
	if(synthetic_irq_unmask_revoke_claim) {
		synthetic_device_claim_t *claim = synthetic_irq_unmask_revoke_claim;
		synthetic_irq_unmask_revoke_claim = NULL;
		synthetic_irq_unmask_revoke_result = device_authority_claim_revoke(claim);
	}
	if(synthetic_irq_unmask_fail_once) {
		int error = synthetic_irq_unmask_fail_once;
		synthetic_irq_unmask_fail_once = 0;
		return error;
	}
	if(!synthetic_irq_registered || vector != synthetic_irq_vector
			|| handler != synthetic_irq_handler || data != synthetic_irq_data)
		return -ENOENT;
	synthetic_irq_masked = false;
	return 0;
}

static void synthetic_accept_interleave_test(process_t *process,
		cap_handle_t proposal, bool consumed) {
	if(synthetic_accept_interleave_mode == 0) return;
	if((synthetic_accept_interleave_mode == 1 && consumed)
			|| (synthetic_accept_interleave_mode == 2 && !consumed)) return;
	synthetic_accept_interleave_close = capability_close(&process->capabilities,
		proposal);
}

static void synthetic_process_destroy(synthetic_test_process_t *owner) {
	if(process_state_load(&owner->process) < PROCESS_DYING) {
		process_state_store(&owner->process, PROCESS_DYING);
		if(!lifetime_anchor_seal(&owner->process.lifetime_anchor)) abort();
		(void)lifetime_anchor_publish_death(&owner->process.lifetime_anchor);
	}
	capability_table_destroy(&owner->process.capabilities);
	process_state_store(&owner->process, PROCESS_DEAD);
	atomic_store(&owner->process.object.lifecycle, KOBJECT_DEAD, ATOMIC_RELEASE);
	kobject_put(&owner->process.object);
	resource_account_release(&owner->account);
}

static int synthetic_claim_lookup(process_t *process, cap_handle_t handle,
		synthetic_device_claim_t **out_claim) {
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_SYNTHETIC_DEVICE_CLAIM,
		CAP_RIGHT_SYNTHETIC_CLAIM_DERIVE, &base);
	*out_claim = ret == 0 ? (synthetic_device_claim_t *)base : NULL;
	return ret;
}

static int synthetic_resource_lookup(process_t *process, cap_handle_t handle,
		synthetic_device_resource_t **out_resource) {
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_SYNTHETIC_DEVICE_RESOURCE,
		CAP_RIGHT_SYNTHETIC_READ | CAP_RIGHT_SYNTHETIC_WRITE
			| CAP_RIGHT_SYNTHETIC_WAIT | CAP_RIGHT_SYNTHETIC_ACK, &base);
	*out_resource = ret == 0 ? (synthetic_device_resource_t *)base : NULL;
	return ret;
}

static void synthetic_wait_release(wait_operation_t *operation) {
	(void)operation;
}

static void synthetic_wait_detach(wait_operation_participant_t *participant) {
	(void)wait_operation_participant_settle(participant);
}

static bool synthetic_wait_create(process_t *process,
		synthetic_wake_record_t **out_wait) {
	wait_operation_t *base = NULL;
	if(wait_operation_create(process->resource_account,
			sizeof(synthetic_wake_record_t), synthetic_wait_release, &base) != 0)
		return false;
	synthetic_wake_record_t *wait = container_of(base,
		synthetic_wake_record_t, operation);
	if(wait_operation_participant_attach(base, &wait->participant,
			synthetic_wait_detach) != 0) {
		wait_operation_put(base);
		return false;
	}
	*out_wait = wait;
	return true;
}

static bool synthetic_claim_and_resource(process_t *installer, process_t *owner,
		cap_handle_t *out_claim_handle, cap_handle_t *out_resource_handle,
		uint64_t *out_generation) {
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(owner, NULL, 1, 10, 100,
		&proposal) == 0);
	device_v1_claim_proposal_t tampered = proposal;
	tampered.members[0].generation++;
	cap_handle_t rejected = UINT64_MAX;
	TEST_CHECK(device_authority_claim_accept(installer, owner, &tampered, 1, 20,
		CAP_RIGHT_SYNTHETIC_CLAIM_ALL, CAP_ENTRY_REVOCABLE, &rejected) == -EPERM
		&& rejected == CAP_HANDLE_INVALID);
	TEST_CHECK(device_authority_claim_accept(installer, owner, &proposal, 1, 20,
		CAP_RIGHT_SYNTHETIC_CLAIM_ALL, CAP_ENTRY_REVOCABLE,
		out_claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(installer, *out_claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = snapshot.devices[0].identity,
		.resource = {
			.identity = snapshot.devices[0].resources[0].identity,
			.length = sizeof(uint64_t),
			.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
				| DEVICE_V1_RESOURCE_RIGHT_READ
				| DEVICE_V1_RESOURCE_RIGHT_WRITE,
		},
	};
	TEST_CHECK(device_resource_derive(installer, claim, &request,
		CAP_RIGHT_SYNTHETIC_DEVICE_ALL, CAP_ENTRY_REVOCABLE,
		out_resource_handle) == 0);
	*out_generation = snapshot.devices[0].generation;
	kobject_put((kobject_t *)claim);
	return true;
}

static bool synthetic_proposal_resource_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	cap_handle_t claim_handle;
	cap_handle_t resource_handle;
	uint64_t generation;
	TEST_CHECK(synthetic_claim_and_resource(&owner.process, &owner.process,
		&claim_handle, &resource_handle, &generation));
	TEST_CHECK(generation == 1);

	synthetic_device_resource_t *resource = NULL;
	TEST_CHECK(synthetic_resource_lookup(&owner.process, resource_handle,
		&resource) == 0);
	uint64_t value = UINT64_MAX;
	uint64_t sequence = UINT64_MAX;
	TEST_CHECK(synthetic_device_read(resource, &owner.process, &value,
		&sequence) == 0 && value == 0 && sequence == 0);
	synthetic_device_waiter_t waiter;
	synthetic_wake_record_t *wake = NULL;
	synthetic_device_waiter_init(&waiter);
	TEST_CHECK(synthetic_wait_create(&owner.process, &wake));
	TEST_CHECK(synthetic_device_waiter_attach(resource, &owner.process, &waiter,
		&wake->operation, &wake->participant) == 0);
	TEST_CHECK(synthetic_device_write(resource, &owner.process,
		UINT64_C(0x1122334455667788)) == 0);
	TEST_CHECK(wait_operation_result(&wake->operation, NULL)
		== WAIT_RESULT_CONDITION);
	wait_operation_put(&wake->operation);
	wait_operation_reap(8);
	TEST_CHECK(synthetic_device_ack(resource, &owner.process, 1) == 0);
	kobject_put((kobject_t *)resource);

	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
	TEST_CHECK(device_authority_claim_revoke(claim) == 0);
	TEST_CHECK(synthetic_resource_lookup(&owner.process, resource_handle,
		&resource) == 0);
	TEST_CHECK(synthetic_device_read(resource, &owner.process, &value,
		&sequence) == -EKEYREVOKED);
	kobject_put((kobject_t *)resource);
	kobject_put((kobject_t *)claim);

	cap_handle_t claim2;
	cap_handle_t resource2;
	uint64_t generation2;
	TEST_CHECK(synthetic_claim_and_resource(&owner.process, &owner.process,
		&claim2, &resource2, &generation2));
	TEST_CHECK(generation2 == 2);
	TEST_CHECK(synthetic_resource_lookup(&owner.process, resource2,
		&resource) == 0);
	TEST_CHECK(synthetic_device_read(resource, &owner.process, &value,
		&sequence) == 0 && value == 0 && sequence == 0);
	kobject_put((kobject_t *)resource);
	TEST_CHECK(capability_close(&owner.process.capabilities, resource2) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim2) == 0);
	process_state_store(&owner.process, PROCESS_DYING);
	TEST_CHECK(lifetime_anchor_seal(&owner.process.lifetime_anchor));
	(void)lifetime_anchor_publish_death(&owner.process.lifetime_anchor);
	synthetic_process_destroy(&owner);
	TEST_CHECK(owner.releases == 1);
	return true;
}

static bool synthetic_owner_death_test(void) {
	synthetic_test_process_t manager;
	synthetic_test_process_t owner;
	synthetic_process_init(&manager);
	synthetic_process_init(&owner);
	cap_handle_t claim_handle;
	cap_handle_t resource_handle;
	uint64_t generation;
	TEST_CHECK(synthetic_claim_and_resource(&manager.process, &owner.process,
		&claim_handle, &resource_handle, &generation));
	synthetic_device_resource_t *resource = NULL;
	TEST_CHECK(synthetic_resource_lookup(&manager.process, resource_handle,
		&resource) == 0);
	synthetic_device_waiter_t waiter;
	synthetic_wake_record_t *wake = NULL;
	synthetic_device_waiter_init(&waiter);
	TEST_CHECK(synthetic_wait_create(&owner.process, &wake));
	TEST_CHECK(synthetic_device_waiter_attach(resource, &owner.process, &waiter,
		&wake->operation, &wake->participant) == 0);
	process_state_store(&owner.process, PROCESS_DYING);
	TEST_CHECK(lifetime_anchor_seal(&owner.process.lifetime_anchor));
	(void)lifetime_anchor_publish_death(&owner.process.lifetime_anchor);
	TEST_CHECK(wait_operation_result(&wake->operation, NULL)
		== WAIT_RESULT_REVOKED);
	wait_operation_put(&wake->operation);
	wait_operation_reap(8);
	uint64_t value;
	uint64_t sequence;
	TEST_CHECK(synthetic_device_read(resource, &owner.process, &value,
		&sequence) == -EKEYREVOKED);
	kobject_put((kobject_t *)resource);
	TEST_CHECK(capability_close(&manager.process.capabilities, resource_handle) == 0);
	TEST_CHECK(capability_close(&manager.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	synthetic_process_destroy(&manager);
	TEST_CHECK(owner.releases == 1 && manager.releases == 1);
	return true;
}

static bool synthetic_owner_death_cleanup_debt_test(void) {
	synthetic_test_process_t manager;
	synthetic_test_process_t owner;
	synthetic_process_init(&manager);
	synthetic_process_init(&owner);
	cap_handle_t claim_handle;
	cap_handle_t resource_handle;
	uint64_t generation;
	TEST_CHECK(synthetic_claim_and_resource(&manager.process, &owner.process,
		&claim_handle, &resource_handle, &generation));
	synthetic_cleanup_fail_stage = SYNTHETIC_DEVICE_CLEANUP_GATE_CLOSE;
	process_state_store(&owner.process, PROCESS_DYING);
	TEST_CHECK(lifetime_anchor_seal(&owner.process.lifetime_anchor));
	TEST_CHECK(lifetime_anchor_publish_death(&owner.process.lifetime_anchor) == 1
		&& process_state_load(&owner.process) == PROCESS_DYING
		&& !lifetime_anchor_is_drained(&owner.process.lifetime_anchor));

	synthetic_retried_process = NULL;
	synthetic_process_retries = 0;
	lifetime_set_test_process_retry(synthetic_process_retry);
	device_authority_reap(DEVICE_V1_MAX_CLAIMS);
	lifetime_set_test_process_retry(NULL);
	TEST_CHECK(synthetic_process_retries == 1
		&& synthetic_retried_process == &owner.process
		&& process_state_load(&owner.process) == PROCESS_DEAD
		&& lifetime_anchor_is_drained(&owner.process.lifetime_anchor));

	TEST_CHECK(capability_close(&manager.process.capabilities, resource_handle) == 0);
	TEST_CHECK(capability_close(&manager.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	synthetic_process_destroy(&manager);
	TEST_CHECK(owner.releases == 1 && manager.releases == 1);
	return true;
}

static bool synthetic_manager_close_revokes_test(void) {
	synthetic_test_process_t manager;
	synthetic_test_process_t owner;
	synthetic_process_init(&manager);
	synthetic_process_init(&owner);
	cap_handle_t manager_handle;
	TEST_CHECK(device_authority_manager_install(&manager.process,
		&manager_handle) == 0);
	cap_handle_t claim_handle;
	cap_handle_t resource_handle;
	uint64_t generation;
	TEST_CHECK(synthetic_claim_and_resource(&manager.process, &owner.process,
		&claim_handle, &resource_handle, &generation));
	TEST_CHECK(synthetic_device_test_bind_manager(&manager.process,
		manager_handle, claim_handle) == 0);
	synthetic_device_resource_t *resource = NULL;
	TEST_CHECK(synthetic_resource_lookup(&manager.process, resource_handle,
		&resource) == 0);
	TEST_CHECK(capability_close(&manager.process.capabilities, manager_handle)
		== 0);
	uint64_t value;
	uint64_t sequence;
	TEST_CHECK(synthetic_device_read(resource, &owner.process, &value,
		&sequence) == -EKEYREVOKED);
	kobject_put((kobject_t *)resource);
	TEST_CHECK(capability_close(&manager.process.capabilities, resource_handle) == 0);
	TEST_CHECK(capability_close(&manager.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	synthetic_process_destroy(&manager);
	return owner.releases == 1 && manager.releases == 1;
}

static bool synthetic_accept_install_rollback_test(void) {
	synthetic_test_process_t owner;
	synthetic_test_process_t installer;
	synthetic_process_init(&owner);
	synthetic_process_init(&installer);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, NULL, 7, 10, 100,
		&proposal) == 0);
	capability_table_stop_accepting(&installer.process.capabilities);
	cap_handle_t claim = UINT64_MAX;
	TEST_CHECK(device_authority_claim_accept(&installer.process, &owner.process,
		&proposal, 7, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim) == -EPIPE
		&& claim == CAP_HANDLE_INVALID);
	TEST_CHECK(device_authority_claim_propose(&owner.process, NULL, 7, 20, 100,
		&proposal) == 0);
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 7, 30, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim) == 0);
	process_state_store(&owner.process, PROCESS_DYING);
	TEST_CHECK(lifetime_anchor_seal(&owner.process.lifetime_anchor));
	(void)lifetime_anchor_publish_death(&owner.process.lifetime_anchor);
	synthetic_process_destroy(&owner);
	synthetic_process_destroy(&installer);
	TEST_CHECK(owner.releases == 1 && installer.releases == 1);
	return true;
}

static bool synthetic_proposal_close_accept_interleaving_test(void) {
	for(uint32_t mode = 1; mode <= 2; mode++) {
		synthetic_test_process_t manager;
		synthetic_test_process_t owner;
		synthetic_process_init(&manager);
		synthetic_process_init(&owner);
		cap_handle_t manager_handle;
		cap_handle_t owner_handle;
		TEST_CHECK(device_authority_manager_install(&manager.process,
			&manager_handle) == 0);
		TEST_CHECK(capability_install(&manager.process.capabilities,
			&owner.process.object,
			ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
				| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
				| CAP_RIGHT_CLOSE, 0,
			&owner_handle) == 0);
		cap_handle_t proposal_handle;
		TEST_CHECK(synthetic_device_test_proposal_install(&manager.process,
			manager_handle, &owner.process, UINT64_MAX, &proposal_handle) == 0);
		syscall_synthetic_device_accept_descriptor_t descriptor = {
			.size = SYSCALL_SYNTHETIC_DEVICE_ACCEPT_DESCRIPTOR_V1_SIZE,
			.version = SYSCALL_ABI_VERSION,
			.owner_process = owner_handle,
			.rights = CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
			.capability_flags = CAP_ENTRY_REVOCABLE,
			.proposal_handle = proposal_handle,
		};
		synthetic_accept_interleave_mode = mode;
		synthetic_accept_interleave_close = INT32_MIN;
		int64_t accepted = synthetic_device_test_accept_descriptor(&manager.process,
			manager_handle, &descriptor);
		if(mode == 1) {
			TEST_CHECK(synthetic_accept_interleave_close == 0 && accepted < 0);
			TEST_CHECK(synthetic_device_test_proposal_install(&manager.process,
				manager_handle, &owner.process, UINT64_MAX, &proposal_handle) == 0);
			descriptor.proposal_handle = proposal_handle;
			synthetic_accept_interleave_mode = 0;
			accepted = synthetic_device_test_accept_descriptor(&manager.process,
				manager_handle, &descriptor);
			TEST_CHECK(accepted > 0);
		} else {
			TEST_CHECK(synthetic_accept_interleave_close == -EBADF && accepted > 0);
		}
		TEST_CHECK(capability_close(&manager.process.capabilities,
			(cap_handle_t)accepted) == 0);
		synthetic_process_destroy(&owner);
		synthetic_process_destroy(&manager);
		TEST_CHECK(owner.releases == 1 && manager.releases == 1);
		synthetic_device_test_reset();
	}
	synthetic_accept_interleave_mode = 0;
	return true;
}

static bool synthetic_owner_rights_test(void) {
	synthetic_test_process_t manager;
	synthetic_test_process_t owner;
	synthetic_process_init(&manager);
	synthetic_process_init(&owner);
	cap_handle_t inspect_only;
	cap_handle_t owner_authority;
	TEST_CHECK(capability_install(&manager.process.capabilities,
		&owner.process.object,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT | CAP_RIGHT_CLOSE, 0,
		&inspect_only) == 0);
	TEST_CHECK(synthetic_device_test_owner_lookup(&manager.process, inspect_only)
		== -EPERM);
	TEST_CHECK(capability_install(&manager.process.capabilities,
		&owner.process.object,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT
			| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
			| CAP_RIGHT_CLOSE, 0,
		&owner_authority) == 0);
	TEST_CHECK(synthetic_device_test_owner_lookup(&manager.process,
		owner_authority) == 0);
	TEST_CHECK(capability_close(&manager.process.capabilities, inspect_only) == 0);
	TEST_CHECK(capability_close(&manager.process.capabilities, owner_authority) == 0);
	synthetic_process_destroy(&owner);
	synthetic_process_destroy(&manager);
	TEST_CHECK(owner.releases == 1 && manager.releases == 1);
	return true;
}

static bool synthetic_mmio_mapping_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resources[0].type == DEVICE_V1_RESOURCE_MMIO)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL && device->resources[0].length == MEM_4K);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		7, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 7, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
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
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_MMIO_RESOURCE_ALL, CAP_ENTRY_REVOCABLE,
		&resource_handle) == 0);
	kobject_t *resource_object = NULL;
	TEST_CHECK(capability_lookup(&owner.process.capabilities, resource_handle,
		KOBJECT_TYPE_DEVICE_MMIO_RESOURCE, CAP_RIGHT_DEVICE_MMIO_MAP,
		&resource_object) == 0);
	synthetic_device_resource_t *resource = (synthetic_device_resource_t *)resource_object;
	cap_handle_t mapping_handle;
	TEST_CHECK(device_mmio_map(&owner.process, resource, 1, MEM_4K,
		UINT64_C(0x400000), DEVICE_MMIO_PROT_READ,
		CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL, 0, &mapping_handle) == -EINVAL);
	TEST_CHECK(device_mmio_map(&owner.process, resource, 0, MEM_4K,
		UINT64_C(0x400000), DEVICE_MMIO_PROT_READ | DEVICE_MMIO_PROT_WRITE,
		CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL, 0, &mapping_handle) == 0);
	TEST_CHECK(synthetic_mmio_maps == 1 && synthetic_mmio_unmaps == 0
		&& synthetic_mmio_last_paddr == UINT64_C(0x100000000)
		&& synthetic_mmio_last_writable);
	TEST_CHECK(synthetic_device_test_advance_mmio_publication(
		device->generation + 1) == 0);
	TEST_CHECK(synthetic_mmio_unmaps == 1
		&& list_empty(&owner.process.address_space.mappings));
	TEST_CHECK(device_mmio_map(&owner.process, resource, 0, MEM_4K,
		UINT64_C(0x400000), DEVICE_MMIO_PROT_READ,
		CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL, 0, &mapping_handle)
		== -ESTALE);
	synthetic_device_mapping_t *mapping = NULL;
	kobject_t *mapping_object = NULL;
	int lookup = capability_lookup(&owner.process.capabilities, mapping_handle,
		KOBJECT_TYPE_DEVICE_MMIO_MAPPING, CAP_RIGHT_DEVICE_MMIO_UNMAP,
		&mapping_object);
	mapping = (synthetic_device_mapping_t *)mapping_object;
	TEST_CHECK(lookup == -EPIPE || lookup == -EKEYREVOKED);
	TEST_CHECK(mapping == NULL);
	kobject_put(resource_object);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&owner.process.capabilities, mapping_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, resource_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	return owner.releases == 1;
}

static bool synthetic_mmio_map_revoke_interleaving_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resources[0].type == DEVICE_V1_RESOURCE_MMIO)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		7, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 7, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[0].identity,
			.length = MEM_4K,
			.rights = DEVICE_V1_RESOURCE_RIGHT_READ,
		},
	};
	cap_handle_t resource_handle;
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_MMIO_RESOURCE_ALL, CAP_ENTRY_REVOCABLE,
		&resource_handle) == 0);
	kobject_t *resource_object = NULL;
	TEST_CHECK(capability_lookup(&owner.process.capabilities, resource_handle,
		KOBJECT_TYPE_DEVICE_MMIO_RESOURCE, CAP_RIGHT_DEVICE_MMIO_MAP,
		&resource_object) == 0);
	synthetic_mmio_map_revoke_claim = claim;
	synthetic_mmio_map_revoke_result = 0;
	cap_handle_t mapping_handle = CAP_HANDLE_INVALID;
	TEST_CHECK(device_mmio_map(&owner.process,
		(synthetic_device_resource_t *)resource_object, 0, MEM_4K,
		UINT64_C(0x400000), DEVICE_MMIO_PROT_READ,
		CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL, 0, &mapping_handle) == -EKEYREVOKED);
	TEST_CHECK(synthetic_mmio_map_revoke_result == -EBUSY
		&& mapping_handle == CAP_HANDLE_INVALID && synthetic_mmio_maps == 1
		&& synthetic_mmio_unmaps == 1
		&& list_empty(&owner.process.address_space.mappings));
	device_authority_reap(DEVICE_V1_MAX_CLAIMS);
	kobject_put(resource_object);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&owner.process.capabilities, resource_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	return owner.releases == 1;
}

static bool synthetic_mmio_publication_cleanup_debt_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resources[0].type == DEVICE_V1_RESOURCE_MMIO)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		7, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 7, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[0].identity,
			.length = MEM_4K,
			.rights = DEVICE_V1_RESOURCE_RIGHT_READ,
		},
	};
	cap_handle_t resource_handle;
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_MMIO_RESOURCE_ALL, CAP_ENTRY_REVOCABLE,
		&resource_handle) == 0);
	kobject_t *resource_object = NULL;
	TEST_CHECK(capability_lookup(&owner.process.capabilities, resource_handle,
		KOBJECT_TYPE_DEVICE_MMIO_RESOURCE, CAP_RIGHT_DEVICE_MMIO_MAP,
		&resource_object) == 0);
	synthetic_device_resource_t *resource =
		(synthetic_device_resource_t *)resource_object;
	cap_handle_t mapping_handle;
	TEST_CHECK(device_mmio_map(&owner.process, resource, 0, MEM_4K,
		UINT64_C(0x400000), DEVICE_MMIO_PROT_READ | DEVICE_MMIO_PROT_WRITE,
		CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL, 0, &mapping_handle) == -EPERM);
	TEST_CHECK(device_mmio_map(&owner.process, resource, 0, MEM_4K,
		UINT64_C(0x400000), DEVICE_MMIO_PROT_READ,
		CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL, 0, &mapping_handle) == 0);
	synthetic_cleanup_fail_stage = SYNTHETIC_DEVICE_CLEANUP_MMIO_UNMAP;
	TEST_CHECK(synthetic_device_test_advance_mmio_publication(
		device->generation + 1) == -EIO);
	TEST_CHECK(synthetic_mmio_unmaps == 0
		&& !list_empty(&owner.process.address_space.mappings));
	device_authority_reap(4);
	TEST_CHECK(synthetic_mmio_unmaps == 1
		&& list_empty(&owner.process.address_space.mappings));
	TEST_CHECK(device_mmio_map(&owner.process, resource, 0, MEM_4K,
		UINT64_C(0x400000), DEVICE_MMIO_PROT_READ,
		CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL, 0, &mapping_handle) == -ESTALE);
	kobject_put(resource_object);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&owner.process.capabilities, mapping_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, resource_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	return owner.releases == 1;
}

static bool synthetic_pio_access_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resources[0].type == DEVICE_V1_RESOURCE_PIO)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL && device->resources[0].base == 0x2f8
		&& device->resources[0].length == 8 && device->resource_count == 2
		&& device->resources[1].type == DEVICE_V1_RESOURCE_IRQ
		&& device->resources[1].base == 0 && device->generation == 1);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		9, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 9, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[0].identity,
			.length = 8,
			.rights = DEVICE_V1_RESOURCE_RIGHT_READ
				| DEVICE_V1_RESOURCE_RIGHT_WRITE,
		},
	};
	cap_handle_t resource_handle;
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_PIO_ALL, CAP_ENTRY_REVOCABLE, &resource_handle) == 0);
	TEST_CHECK(device_pio_write_syscall(&owner.process, resource_handle, 0, 1,
		0xa5) == 0 && synthetic_pio_port == 0x2f8
		&& synthetic_pio_width == 1 && synthetic_pio_value == 0xa5);
	TEST_CHECK(device_pio_read_syscall(&owner.process, resource_handle, 5, 1)
		== 0xa5 && synthetic_pio_port == 0x2fd);
	TEST_CHECK(device_pio_read_syscall(&owner.process, resource_handle, 0, 3)
		== -EINVAL);
	TEST_CHECK(device_pio_read_syscall(&owner.process, resource_handle, 7, 2)
		== -ERANGE);
	TEST_CHECK(device_pio_write_syscall(&owner.process, resource_handle, 0, 1,
		0x100) == -ERANGE);
	cap_handle_t read_only;
	TEST_CHECK(capability_duplicate(&owner.process.capabilities, resource_handle,
		CAP_RIGHT_DEVICE_PIO_READ | CAP_RIGHT_CLOSE, 0, &read_only) == 0);
	TEST_CHECK(device_pio_write_syscall(&owner.process, read_only, 0, 1, 1)
		== -EPERM);
	synthetic_pio_operation_count = 0;
	TEST_CHECK(device_authority_claim_revoke(claim) == 0);
	const synthetic_pio_operation_t neutralize[] = {
		{true, 0x2fb, 3},
		{true, 0x2f9, 0},
		{true, 0x2fc, 0},
		{true, 0x2fa, 7},
		{false, 0x2fa, 0},
		{false, 0x2fd, 0},
		{false, 0x2f8, 0},
	};
	TEST_CHECK(synthetic_pio_operation_count == TEST_ARRAY_SIZE(neutralize)
		&& memcmp(synthetic_pio_operations, neutralize,
			sizeof(neutralize)) == 0);
	TEST_CHECK(device_pio_read_syscall(&owner.process, resource_handle, 0, 1)
		== -EKEYREVOKED);
	device_v1_snapshot_t generation2;
	TEST_CHECK(device_authority_snapshot(&generation2) == 0);
	const device_v1_snapshot_device_t *pio2 = NULL;
	for(uint16_t i = 0; i < generation2.device_count; i++)
		if(generation2.devices[i].resources[0].type == DEVICE_V1_RESOURCE_PIO)
			pio2 = &generation2.devices[i];
	TEST_CHECK(pio2 != NULL && pio2->generation == 2);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&owner.process.capabilities, read_only) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, resource_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	return owner.releases == 1;
}

static bool synthetic_pio_claim(synthetic_test_process_t *owner,
		cap_handle_t *out_claim_handle, cap_handle_t *out_resource_handle,
		synthetic_device_claim_t **out_claim) {
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resources[0].type == DEVICE_V1_RESOURCE_PIO)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner->process, &device->identity,
		21, 10, 100, &proposal) == 0);
	TEST_CHECK(device_authority_claim_accept(&owner->process, &owner->process,
		&proposal, 21, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, out_claim_handle) == 0);
	TEST_CHECK(synthetic_claim_lookup(&owner->process, *out_claim_handle,
		out_claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[0].identity,
			.length = device->resources[0].length,
			.rights = DEVICE_V1_RESOURCE_RIGHT_READ
				| DEVICE_V1_RESOURCE_RIGHT_WRITE,
		},
	};
	TEST_CHECK(device_resource_derive(&owner->process, *out_claim,
		&request, CAP_RIGHT_DEVICE_PIO_ALL, CAP_ENTRY_REVOCABLE,
		out_resource_handle) == 0);
	return true;
}

static bool synthetic_pio_gate_case(synthetic_pio_interleave_mode_t mode,
		bool write) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	cap_handle_t claim_handle;
	cap_handle_t resource_handle;
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_pio_claim(&owner, &claim_handle, &resource_handle,
		&claim));
	cap_handle_t manager_handle = CAP_HANDLE_INVALID;
	if(mode == SYNTHETIC_PIO_INTERLEAVE_MANAGER_DETACH) {
		TEST_CHECK(device_authority_manager_install(&owner.process,
			&manager_handle) == 0);
		TEST_CHECK(synthetic_device_test_bind_manager(&owner.process,
			manager_handle, claim_handle) == 0);
	}
	synthetic_pio_interleave_process = &owner.process;
	synthetic_pio_interleave_claim = claim;
	synthetic_pio_interleave_resource = resource_handle;
	synthetic_pio_interleave_manager = manager_handle;
	synthetic_pio_interleave_result = INT32_MIN;
	synthetic_pio_interleave_new_operation = INT32_MIN;
	synthetic_pio_interleave_mode = mode;
	synthetic_pio_operation_count = 0;
	synthetic_pio_value = 0xa5;
	device_v1_snapshot_t before;
	TEST_CHECK(device_authority_snapshot(&before) == 0);
	int64_t operation = write
		? device_pio_write_syscall(&owner.process, resource_handle, 0, 1, 0xa5)
		: device_pio_read_syscall(&owner.process, resource_handle, 0, 1);
	int64_t expected_operation = write ? 0
		: mode == SYNTHETIC_PIO_INTERLEAVE_TWO_OPERATIONS ? 0x5a : 0xa5;
	TEST_CHECK(operation == expected_operation);
	TEST_CHECK(synthetic_pio_interleave_depth == 0);
	if(mode == SYNTHETIC_PIO_INTERLEAVE_CAP_CLOSE) {
		TEST_CHECK(synthetic_pio_interleave_result == 0
			&& device_pio_read_syscall(&owner.process, resource_handle, 0, 1)
				== -EBADF);
		TEST_CHECK(device_authority_claim_revoke(claim) == 0);
	} else {
		if(mode == SYNTHETIC_PIO_INTERLEAVE_REVOKE)
			TEST_CHECK(synthetic_pio_interleave_result == -EBUSY
				&& synthetic_pio_interleave_new_operation == -EKEYREVOKED);
		else if(mode == SYNTHETIC_PIO_INTERLEAVE_TWO_OPERATIONS)
			TEST_CHECK(synthetic_pio_interleave_result == 0
				&& synthetic_pio_interleave_new_operation == -EKEYREVOKED);
		else if(mode == SYNTHETIC_PIO_INTERLEAVE_OWNER_DEATH)
			TEST_CHECK(synthetic_pio_interleave_result == 1);
		else TEST_CHECK(synthetic_pio_interleave_result == 0);
		device_v1_snapshot_t debt;
		TEST_CHECK(device_authority_snapshot(&debt) == 0
			&& debt.epoch == before.epoch);
		if(mode == SYNTHETIC_PIO_INTERLEAVE_OWNER_DEATH) {
			synthetic_retried_process = NULL;
			synthetic_process_retries = 0;
			lifetime_set_test_process_retry(synthetic_process_retry);
		}
		device_authority_reap(DEVICE_V1_MAX_CLAIMS);
		if(mode == SYNTHETIC_PIO_INTERLEAVE_OWNER_DEATH)
			lifetime_set_test_process_retry(NULL);
		device_v1_snapshot_t committed;
		TEST_CHECK(device_authority_snapshot(&committed) == 0
			&& committed.epoch == before.epoch + 1);
		if(mode == SYNTHETIC_PIO_INTERLEAVE_OWNER_DEATH)
			TEST_CHECK(lifetime_anchor_is_drained(&owner.process.lifetime_anchor)
				&& synthetic_process_retries == 1
				&& synthetic_retried_process == &owner.process);
	}
	synthetic_pio_interleave_mode = SYNTHETIC_PIO_INTERLEAVE_NONE;
	kobject_put((kobject_t *)claim);
	if(mode != SYNTHETIC_PIO_INTERLEAVE_CAP_CLOSE)
		TEST_CHECK(capability_close(&owner.process.capabilities, resource_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	TEST_CHECK(owner.releases == 1);
	return true;
}

static bool synthetic_pio_operation_gate_test(void) {
	TEST_CHECK(synthetic_pio_gate_case(SYNTHETIC_PIO_INTERLEAVE_REVOKE, false));
	synthetic_device_test_reset();
	TEST_CHECK(synthetic_pio_gate_case(SYNTHETIC_PIO_INTERLEAVE_REVOKE, true));
	synthetic_device_test_reset();
	TEST_CHECK(synthetic_pio_gate_case(
		SYNTHETIC_PIO_INTERLEAVE_TWO_OPERATIONS, false));
	synthetic_device_test_reset();
	TEST_CHECK(synthetic_pio_gate_case(
		SYNTHETIC_PIO_INTERLEAVE_OWNER_DEATH, false));
	synthetic_device_test_reset();
	TEST_CHECK(synthetic_pio_gate_case(
		SYNTHETIC_PIO_INTERLEAVE_MANAGER_DETACH, true));
	synthetic_device_test_reset();
	TEST_CHECK(synthetic_pio_gate_case(SYNTHETIC_PIO_INTERLEAVE_CAP_CLOSE, false));
	return true;
}

static bool synthetic_irq_resource_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resource_count == 2
				&& snapshot.devices[i].resources[1].type == DEVICE_V1_RESOURCE_IRQ)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		11, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 11, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[1].identity,
			.length = 1,
			.rights = device->resources[1].rights,
		},
	};
	cap_handle_t irq_handle;
	synthetic_irq_register_fail_once = -EIO;
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_IRQ_ALL, CAP_ENTRY_REVOCABLE, &irq_handle) == -EIO
		&& !synthetic_irq_registered);
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_IRQ_ALL, CAP_ENTRY_REVOCABLE, &irq_handle) == 0);
	TEST_CHECK(synthetic_irq_registered && synthetic_irq_masked
		&& synthetic_irq_vector >= 0x40 && synthetic_irq_vector <= 0x7f);
	synthetic_irq_unmask_fail_once = -EIO;
	TEST_CHECK(device_irq_arm_syscall(&owner.process, irq_handle, 0) == -EIO
		&& synthetic_irq_masked);
	TEST_CHECK(device_irq_arm_syscall(&owner.process, irq_handle, 0) == 0
		&& !synthetic_irq_masked);
	TEST_CHECK(synthetic_device_test_irq_fire() == 0 && synthetic_irq_masked);
	synthetic_irq_unmask_fail_once = -EIO;
	TEST_CHECK(device_irq_ack_and_unmask_syscall(&owner.process, irq_handle, 1)
		== -EIO && synthetic_irq_masked);
	TEST_CHECK(device_irq_ack_and_unmask_syscall(&owner.process, irq_handle, 1)
		== 0 && !synthetic_irq_masked);
	synthetic_irq_mask_fail_once = -EIO;
	TEST_CHECK(device_irq_mask_syscall(&owner.process, irq_handle) == -EIO
		&& !synthetic_irq_masked);
	TEST_CHECK(device_irq_mask_syscall(&owner.process, irq_handle) == 0
		&& synthetic_irq_masked);
	TEST_CHECK(device_irq_arm_syscall(&owner.process, irq_handle, 1) == 0
		&& !synthetic_irq_masked);
	synthetic_irq_unregister_fail_once = -EIO;
	TEST_CHECK(device_authority_claim_revoke(claim) == -EIO
		&& synthetic_irq_registered && synthetic_irq_masked);
	TEST_CHECK(device_authority_claim_revoke(claim) == 0);
	TEST_CHECK(!synthetic_irq_registered);
	TEST_CHECK(device_irq_mask_syscall(&owner.process, irq_handle)
		== -EKEYREVOKED);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&owner.process.capabilities, irq_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	return owner.releases == 1;
}

static bool synthetic_irq_install_rollback_vector_debt_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resource_count == 2
				&& snapshot.devices[i].resources[1].type == DEVICE_V1_RESOURCE_IRQ)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		14, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 14, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[1].identity,
			.length = 1,
			.rights = device->resources[1].rights,
		},
	};
	synthetic_irq_unregister_calls = 0;
	synthetic_irq_registered_revoke_claim = claim;
	synthetic_irq_registered_revoke_result = INT32_MIN;
	external_vector_test_fail_release_once(-EIO);
	cap_handle_t irq_handle = CAP_HANDLE_INVALID;
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_IRQ_ALL, CAP_ENTRY_REVOCABLE, &irq_handle) == -EIO
		&& irq_handle == CAP_HANDLE_INVALID
		&& synthetic_irq_registered_revoke_result == 0
		&& !synthetic_irq_registered && synthetic_irq_unregister_calls == 1);
	device_authority_reap(DEVICE_V1_MAX_CLAIMS);
	TEST_CHECK(synthetic_irq_unregister_calls == 1);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	return owner.releases == 1;
}

static bool synthetic_irq_owner_death_vector_debt_test(void) {
	synthetic_test_process_t manager;
	synthetic_test_process_t owner;
	synthetic_process_init(&manager);
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resource_count == 2
				&& snapshot.devices[i].resources[1].type == DEVICE_V1_RESOURCE_IRQ)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		15, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&manager.process, &owner.process,
		&proposal, 15, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&manager.process, claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[1].identity,
			.length = 1,
			.rights = device->resources[1].rights,
		},
	};
	cap_handle_t irq_handle;
	TEST_CHECK(device_resource_derive(&manager.process, claim, &request,
		CAP_RIGHT_DEVICE_IRQ_ALL, CAP_ENTRY_REVOCABLE, &irq_handle) == 0);
	synthetic_irq_unregister_calls = 0;
	external_vector_test_fail_release_once(-EIO);
	process_state_store(&owner.process, PROCESS_DYING);
	TEST_CHECK(lifetime_anchor_seal(&owner.process.lifetime_anchor));
	TEST_CHECK(lifetime_anchor_publish_death(&owner.process.lifetime_anchor) == 1
		&& !lifetime_anchor_is_drained(&owner.process.lifetime_anchor)
		&& !synthetic_irq_registered && synthetic_irq_unregister_calls == 1);
	synthetic_retried_process = NULL;
	synthetic_process_retries = 0;
	lifetime_set_test_process_retry(synthetic_process_retry);
	device_authority_reap(DEVICE_V1_MAX_CLAIMS);
	lifetime_set_test_process_retry(NULL);
	TEST_CHECK(synthetic_irq_unregister_calls == 1
		&& lifetime_anchor_is_drained(&owner.process.lifetime_anchor)
		&& synthetic_process_retries == 1
		&& synthetic_retried_process == &owner.process
		&& process_state_load(&owner.process) == PROCESS_DEAD);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&manager.process.capabilities, irq_handle) == 0);
	TEST_CHECK(capability_close(&manager.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	synthetic_process_destroy(&manager);
	return owner.releases == 1 && manager.releases == 1;
}

static bool synthetic_irq_revoke_race_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resource_count == 2
				&& snapshot.devices[i].resources[1].type == DEVICE_V1_RESOURCE_IRQ)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		12, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 12, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[1].identity,
			.length = 1,
			.rights = device->resources[1].rights,
		},
	};
	cap_handle_t irq_handle;
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_IRQ_ALL, CAP_ENTRY_REVOCABLE, &irq_handle) == 0);
	synthetic_irq_unmask_revoke_claim = claim;
	synthetic_irq_unmask_revoke_result = INT32_MIN;
	size_t event_start = synthetic_irq_event_count;
	TEST_CHECK(device_irq_arm_syscall(&owner.process, irq_handle, 0)
		== -EKEYREVOKED);
	TEST_CHECK(synthetic_irq_unmask_revoke_result == -EBUSY
		&& synthetic_irq_masked && synthetic_irq_event_count >= event_start + 2
		&& synthetic_irq_events[event_start] == 4
		&& synthetic_irq_events[event_start + 1] == 3);
	TEST_CHECK(device_authority_claim_revoke(claim) == 0
		&& !synthetic_irq_registered);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&owner.process.capabilities, irq_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	return owner.releases == 1;
}

static bool synthetic_irq_handler_mask_failure_test(void) {
	synthetic_test_process_t owner;
	synthetic_process_init(&owner);
	device_v1_snapshot_t snapshot;
	TEST_CHECK(device_authority_snapshot(&snapshot) == 0);
	const device_v1_snapshot_device_t *device = NULL;
	for(uint16_t i = 0; i < snapshot.device_count; i++)
		if(snapshot.devices[i].resource_count == 2
				&& snapshot.devices[i].resources[1].type == DEVICE_V1_RESOURCE_IRQ)
			device = &snapshot.devices[i];
	TEST_CHECK(device != NULL);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_authority_claim_propose(&owner.process, &device->identity,
		13, 10, 100, &proposal) == 0);
	cap_handle_t claim_handle;
	TEST_CHECK(device_authority_claim_accept(&owner.process, &owner.process,
		&proposal, 13, 20, CAP_RIGHT_SYNTHETIC_CLAIM_ALL,
		CAP_ENTRY_REVOCABLE, &claim_handle) == 0);
	synthetic_device_claim_t *claim = NULL;
	TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
	device_v1_resource_authority_t request = {
		.device_identity = device->identity,
		.resource = {
			.identity = device->resources[1].identity,
			.length = 1,
			.rights = device->resources[1].rights,
		},
	};
	cap_handle_t irq_handle;
	TEST_CHECK(device_resource_derive(&owner.process, claim, &request,
		CAP_RIGHT_DEVICE_IRQ_ALL, CAP_ENTRY_REVOCABLE, &irq_handle) == 0);
	TEST_CHECK(device_irq_arm_syscall(&owner.process, irq_handle, 0) == 0);
	synthetic_irq_mask_fail_once = -EIO;
	TEST_CHECK(synthetic_device_test_irq_fire() == 0 && !synthetic_irq_masked);
	TEST_CHECK(device_irq_mask_syscall(&owner.process, irq_handle) == -EKEYREVOKED);
	TEST_CHECK(device_authority_claim_revoke(claim) == 0
		&& !synthetic_irq_registered && synthetic_irq_masked);
	device_authority_reap(DEVICE_V1_MAX_CLAIMS);
	kobject_put((kobject_t *)claim);
	TEST_CHECK(capability_close(&owner.process.capabilities, irq_handle) == 0);
	TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
	synthetic_process_destroy(&owner);
	return owner.releases == 1;
}

static bool synthetic_cleanup_fault_test(void) {
	const uint32_t stages[] = { SYNTHETIC_DEVICE_CLEANUP_GATE_CLOSE,
		SYNTHETIC_DEVICE_CLEANUP_WAITER_REVOKE,
		SYNTHETIC_DEVICE_CLEANUP_MMIO_UNMAP,
		SYNTHETIC_DEVICE_CLEANUP_TLB_ACK };
	for(size_t stage_index = 0; stage_index < TEST_ARRAY_SIZE(stages);
			stage_index++) {
		uint32_t stage = stages[stage_index];
		synthetic_test_process_t owner;
		synthetic_process_init(&owner);
		cap_handle_t claim_handle;
		cap_handle_t resource_handle;
		uint64_t generation;
		TEST_CHECK(synthetic_claim_and_resource(&owner.process, &owner.process,
			&claim_handle, &resource_handle, &generation));
		synthetic_device_claim_t *claim = NULL;
		TEST_CHECK(synthetic_claim_lookup(&owner.process, claim_handle, &claim) == 0);
		synthetic_device_resource_t *resource = NULL;
		TEST_CHECK(synthetic_resource_lookup(&owner.process, resource_handle,
			&resource) == 0);
		device_v1_snapshot_t before;
		TEST_CHECK(device_authority_snapshot(&before) == 0);
		synthetic_cleanup_fail_stage = stage;
		uint32_t calls = synthetic_cleanup_stage_calls[stage];
		TEST_CHECK(device_authority_claim_revoke(claim) == -EIO
			&& synthetic_cleanup_stage_calls[stage] == calls + 1);
		uint64_t value;
		uint64_t sequence;
		TEST_CHECK(synthetic_device_read(resource, &owner.process, &value,
			&sequence) == -EKEYREVOKED);
		device_v1_claim_proposal_t blocked;
		TEST_CHECK(device_authority_claim_propose(&owner.process, NULL, 1, 20, 100,
			&blocked) == -EBUSY);
		device_v1_snapshot_t debt;
		TEST_CHECK(device_authority_snapshot(&debt) == 0
			&& debt.epoch == before.epoch
			&& debt.devices[0].generation == generation);
		TEST_CHECK(device_authority_claim_revoke(claim) == 0);
		device_v1_snapshot_t committed;
		TEST_CHECK(device_authority_snapshot(&committed) == 0
			&& committed.epoch == before.epoch + 1
			&& committed.devices[0].generation == generation + 1);
		TEST_CHECK(synthetic_device_read(resource, &owner.process, &value,
			&sequence) == -EKEYREVOKED);
		kobject_put((kobject_t *)resource);
		kobject_put((kobject_t *)claim);
		TEST_CHECK(capability_close(&owner.process.capabilities, resource_handle) == 0);
		TEST_CHECK(capability_close(&owner.process.capabilities, claim_handle) == 0);
		synthetic_process_destroy(&owner);
		TEST_CHECK(owner.releases == 1);
		synthetic_device_test_reset();
	}
	return true;
}

bool synthetic_device_test(void) {
	capability_test_backend_t capability_backend = {
		.allocate = capability_host_allocate,
		.free = capability_host_free,
		.lock = capability_host_lock,
		.unlock = capability_host_unlock,
	};
	device_test_backend_t synthetic_backend = {
		.allocate = synthetic_allocate_test,
		.free = synthetic_free_test,
		.lock = synthetic_lock_test,
		.unlock = synthetic_unlock_test,
		.pio_read = synthetic_pio_read_test,
		.pio_write = synthetic_pio_write_test,
		.pio_operation = synthetic_pio_operation_test,
		.map_physical = synthetic_mmio_map_test,
		.unmap_physical = synthetic_mmio_unmap_test,
		.cleanup_stage = synthetic_cleanup_stage_test,
		.irq_route = synthetic_irq_route_test,
		.irq_register_masked = synthetic_irq_register_test,
		.irq_unregister = synthetic_irq_unregister_test,
		.irq_mask = synthetic_irq_mask_test,
		.irq_unmask = synthetic_irq_unmask_test,
		.irq_registered = synthetic_irq_registered_test,
		.accept_interleave = synthetic_accept_interleave_test,
	};
	capability_set_test_backend(&capability_backend);
	device_test_backend_set(&synthetic_backend);
	wait_operation_set_test_backend(&(wait_operation_test_backend_t) {
		.allocate = synthetic_allocate_test,
		.free = synthetic_free_test,
	});
	synthetic_device_test_reset();
	bool result = synthetic_proposal_resource_test();
	synthetic_device_test_reset();
	result = result && synthetic_owner_death_test();
	synthetic_device_test_reset();
	result = result && synthetic_owner_death_cleanup_debt_test();
	synthetic_device_test_reset();
	result = result && synthetic_manager_close_revokes_test();
	synthetic_device_test_reset();
	result = result && synthetic_accept_install_rollback_test();
	synthetic_device_test_reset();
	result = result && synthetic_proposal_close_accept_interleaving_test();
	synthetic_device_test_reset();
	result = result && synthetic_owner_rights_test();
	synthetic_device_test_reset();
	result = result && synthetic_pio_access_test();
	synthetic_device_test_reset();
	result = result && synthetic_pio_operation_gate_test();
	synthetic_device_test_reset();
	result = result && synthetic_irq_resource_test();
	synthetic_device_test_reset();
	result = result && synthetic_irq_install_rollback_vector_debt_test();
	synthetic_device_test_reset();
	result = result && synthetic_irq_owner_death_vector_debt_test();
	synthetic_device_test_reset();
	result = result && synthetic_irq_revoke_race_test();
	synthetic_device_test_reset();
	result = result && synthetic_irq_handler_mask_failure_test();
	synthetic_device_test_reset();
	synthetic_mmio_maps = 0;
	synthetic_mmio_unmaps = 0;
	result = result && synthetic_mmio_mapping_test();
	synthetic_device_test_reset();
	synthetic_mmio_maps = 0;
	synthetic_mmio_unmaps = 0;
	result = result && synthetic_mmio_map_revoke_interleaving_test();
	synthetic_device_test_reset();
	synthetic_mmio_maps = 0;
	synthetic_mmio_unmaps = 0;
	result = result && synthetic_mmio_publication_cleanup_debt_test();
	synthetic_device_test_reset();
	result = result && synthetic_cleanup_fault_test();
	synthetic_device_test_reset();
	result = result && synthetic_live_allocations == 0;
	device_test_backend_set(NULL);
	capability_set_test_backend(NULL);
	wait_operation_set_test_backend(NULL);
	return result;
}
