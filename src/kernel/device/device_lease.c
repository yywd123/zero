#include <kernel/device_lease.h>

#include <kernel/apic.h>
#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/deadline.h>
#include <kernel/device_irq_route_msi_pci.h>
#include <kernel/device_irq_route_msix.h>
#include <kernel/device_irq_route_msix_pci.h>
#include <kernel/external_vector.h>
#include <kernel/intr.h>
#include <kernel/paging.h>
#include <kernel/log.h>
#include <kernel/panic.h>
#include <kernel/quota_domain.h>
#include <kernel/sched.h>
#include <kernel/user_copy.h>
#include <kernel/wait_operation.h>
#include <kernel/vtd.h>
#include <utils/lock.h>
#include <kernel/vtd_allowing_domain.h>
#include <kernel/vtd_allowing_runtime.h>
#include <kernel/vtd_boot_rmrr.h>

#include <drv/pci.h>

#include <mm/memory_object.h>
#include <mm/pmem.h>

#include <zero/errno.h>
#include <zero/experimental/device_lease.h>

#include <utils/memutils.h>

#ifdef ZERO_HOST_TEST
int64_t device_lease_open_syscall(process_t *process, uint64_t bdf) { (void)process; (void)bdf; return -ENOSYS; }
int64_t device_lease_dma_role_syscall(process_t *process, uint64_t lease, uint64_t role, uint64_t direction, uint64_t length, uintptr_t user_result) { (void)process; (void)lease; (void)role; (void)direction; (void)length; (void)user_result; return -ENOSYS; }
int64_t device_lease_allow_syscall(process_t *process, uint64_t lease) { (void)process; (void)lease; return -ENOSYS; }
int64_t device_lease_msix_route_syscall(process_t *process, uint64_t lease) { (void)process; (void)lease; return -ENOSYS; }
int64_t device_lease_arm_syscall(process_t *process, uint64_t lease) { (void)process; (void)lease; return -ENOSYS; }
int64_t device_lease_revoke_syscall(process_t *process, uint64_t lease) { (void)process; (void)lease; return -ENOSYS; }
int64_t device_lease_wait_irq_syscall(process_t *process, uint64_t lease, uint64_t since_sequence, uint64_t deadline_ns, uint64_t flags, uintptr_t user_event) { (void)process; (void)lease; (void)since_sequence; (void)deadline_ns; (void)flags; (void)user_event; return -ENOSYS; }
void device_lease_process_exit(process_t *process) { (void)process; }
#else

#define DEVICE_LEASE_SLOTS 4U
#define DEVICE_LEASE_MAX_ROLES ZERO_EXPERIMENTAL_DEVICE_LEASE_MAX_ROLES
#define DEVICE_LEASE_ROLE_BYTES ZERO_EXPERIMENTAL_DEVICE_LEASE_ROLE_BYTES
#define DEVICE_LEASE_IOVA_BASE UINT64_C(0x100000)
#define DEVICE_LEASE_BAR0_BYTES UINT32_C(0x4000)

typedef struct device_lease_role {
	bool used;
	dma_iova_direction_t direction;
	uint64_t iova;
	memory_object_t *object;
} device_lease_role_t;

typedef struct device_lease_msix_backend {
	struct device_lease *lease;
	device_irq_route_msix_pci_address_t address;
	device_irq_route_msix_pci_cap_t cap;
} device_lease_msix_backend_t;

typedef struct device_lease {
	bool used;
	unsigned slot;
	process_t *owner;
	uint32_t generation;
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	uint16_t requester;
	uintptr_t bar0_phys;
	uintptr_t bar0_uc;
	uint32_t bar0_length;
	vtd_requester_audit_t audit;
	vtd_allowing_domain_t domain;
	bool domain_ready;
	vtd_allowing_runtime_t runtime;
	device_lease_role_t roles[DEVICE_LEASE_MAX_ROLES];
	unsigned role_count;
	device_irq_route_msix_pci_ops_t pci_ops;
	device_lease_msix_backend_t msix_backend;
	device_irq_route_msix_t route;
	bool msi_route;
	device_irq_route_msi_pci_address_t msi_address;
	device_irq_route_msi_pci_cap_t msi_cap;
	bool route_ready;
	uint8_t vector;
	bool vector_allocated;
	bool handler_installed;
	bool msix_enabled;
	bool bus_master;
	uint64_t irq_sequence;
	unsigned state; /* 1 OPEN, 2 ALLOWING, 3 ROUTED, 4 ARMED */
} device_lease_t;

static device_lease_t g_leases[DEVICE_LEASE_SLOTS];
static vtd_allowing_domain_pool_t g_allowing_domain_pool;
static uint32_t g_lease_generation;
static irq_spinlock_t g_lease_irq_lock;
static wait_operation_t *g_lease_irq_waiters[DEVICE_LEASE_SLOTS];

static uint64_t lease_handle_value(unsigned slot, uint32_t generation) {
	return ((uint64_t)generation << 8) | (uint64_t)(slot + 1U);
}

static device_lease_t *lease_from_handle(process_t *process, uint64_t handle) {
	if(!process || !process->root_occupant || handle == 0) return NULL;
	unsigned slot_plus = (unsigned)(handle & 0xffU);
	if(slot_plus == 0 || slot_plus > DEVICE_LEASE_SLOTS) return NULL;
	uint32_t generation = (uint32_t)(handle >> 8);
	device_lease_t *lease = &g_leases[slot_plus - 1U];
	if(!lease->used || lease->owner != process
			|| lease->generation != generation)
		return NULL;
	return lease;
}

static int lease_pci_read_config(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t *value) {
	(void)context;
	if(!address || !value || (width != 1u && width != 2u && width != 4u))
		return -EINVAL;
	uint32_t result = pci_read_config_segment(address->segment,
		address->bus, address->device, address->function, offset, width);
	if(width == 1u) result &= 0xffU;
	else if(width == 2u) result &= 0xffffU;
	*value = result;
	return 0;
}

static int lease_pci_write_config(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint16_t offset, uint8_t width, uint32_t value) {
	(void)context;
	if(!address || (width != 1u && width != 2u && width != 4u))
		return -EINVAL;
	pci_write_config_segment(address->segment, address->bus,
		address->device, address->function, offset, value, width);
	return 0;
}

static int lease_pci_read_table(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint32_t offset, uint32_t *value) {
	device_lease_t *lease = context;
	(void)address;
	if(!lease || !value || !lease->bar0_uc
			|| offset > lease->bar0_length - 4U || (offset & 3U) != 0)
		return -ERANGE;
	*value = *(volatile uint32_t *)(lease->bar0_uc + offset);
	return 0;
}

static int lease_pci_write_table(void *context,
		const device_irq_route_msix_pci_address_t *address,
		uint32_t offset, uint32_t value) {
	device_lease_t *lease = context;
	(void)address;
	if(!lease || !lease->bar0_uc
			|| offset > lease->bar0_length - 4U || (offset & 3U) != 0)
		return -ERANGE;
	*(volatile uint32_t *)(lease->bar0_uc + offset) = value;
	return 0;
}

static int lease_msix_write_entry(void *context,
		const device_irq_route_msix_identity_t *identity,
		uint64_t address, uint32_t data, bool masked) {
	device_lease_msix_backend_t *backend = context;
	device_lease_t *lease = backend->lease;
	return device_irq_route_msix_pci_write_entry(&lease->pci_ops,
		&backend->address, &backend->cap, identity->table_entry,
		address, data, masked);
}

static int lease_msix_read_entry(void *context,
		const device_irq_route_msix_identity_t *identity,
		uint64_t *address, uint32_t *data, bool *masked) {
	device_lease_msix_backend_t *backend = context;
	device_lease_t *lease = backend->lease;
	return device_irq_route_msix_pci_read_entry(&lease->pci_ops,
		&backend->address, &backend->cap, identity->table_entry,
		address, data, masked);
}

static int lease_msix_uninstall(void *context,
		const device_irq_route_msix_identity_t *identity) {
	device_lease_msix_backend_t *backend = context;
	device_lease_t *lease = backend->lease;
	uint64_t address = 0;
	uint32_t data = 0;
	bool masked = false;
	int ret = device_irq_route_msix_pci_read_entry(&lease->pci_ops,
		&backend->address, &backend->cap, identity->table_entry,
		&address, &data, &masked);
	if(ret != 0) return ret;
	return masked ? 0 : -EIO;
}

static const device_irq_route_msix_backend_t g_lease_msix_ops = {
	.write_entry = lease_msix_write_entry,
	.read_entry = lease_msix_read_entry,
	.uninstall = lease_msix_uninstall,
};

typedef struct device_lease_irq_wait {
	wait_operation_t operation;
	deadline_node_t deadline;
	wait_operation_participant_t source_participant;
	wait_operation_participant_t deadline_participant;
	unsigned slot;
	uint64_t deadline_ns;
	uint64_t deadline_generation;
	bool deadline_charged;
} device_lease_irq_wait_t;

static void lease_irq_wait_detach(wait_operation_participant_t *participant) {
	device_lease_irq_wait_t *wait = container_of(participant,
		device_lease_irq_wait_t, source_participant);
	irq_flags_t flags = irq_spinlock_acquire(&g_lease_irq_lock);
	if(wait->slot < DEVICE_LEASE_SLOTS
			&& g_lease_irq_waiters[wait->slot] == &wait->operation)
		g_lease_irq_waiters[wait->slot] = NULL;
	irq_spinlock_release(&g_lease_irq_lock, flags);
	(void)wait_operation_participant_settle(participant);
}

static void lease_irq_wait_deadline_detach(
		wait_operation_participant_t *participant) {
	device_lease_irq_wait_t *wait = container_of(participant,
		device_lease_irq_wait_t, deadline_participant);
	if(deadline_try_detach(&wait->deadline, wait->deadline_generation))
		(void)wait_operation_participant_settle(participant);
}

static void lease_irq_wait_deadline_expire(void *context, uint64_t generation) {
	device_lease_irq_wait_t *wait = context;
	if(wait->deadline_generation == generation
			&& wait_operation_complete(&wait->operation,
				WAIT_RESULT_TIMEOUT, 0))
		(void)sched_wait_operation_wake(&wait->operation);
}

static void lease_irq_wait_release(wait_operation_t *operation) {
	device_lease_irq_wait_t *wait = container_of(operation,
		device_lease_irq_wait_t, operation);
	if(wait->deadline_charged
			&& quota_account_debit(operation->account, QUOTA_DEADLINES, 1) != 0)
		panic("device lease IRQ wait: deadline charge mismatch");
}

static int lease_irq_wait_prepare(quota_account_t *account,
		uint64_t deadline_ns, wait_operation_t **out_operation) {
	if(!account || !out_operation) return -EINVAL;
	*out_operation = NULL;
	wait_operation_t *base = NULL;
	int ret = wait_operation_create(account, sizeof(device_lease_irq_wait_t),
		lease_irq_wait_release, &base);
	if(ret != 0) return ret;
	device_lease_irq_wait_t *wait = container_of(base,
		device_lease_irq_wait_t, operation);
	deadline_node_init(&wait->deadline);
	wait->slot = DEVICE_LEASE_SLOTS;
	wait->deadline_ns = deadline_ns;
	wait->deadline_generation = 0;
	wait->deadline_charged = false;
	ret = wait_operation_participant_attach(&wait->operation,
		&wait->source_participant, lease_irq_wait_detach);
	if(ret != 0) goto fail;
	if(deadline_ns != UINT64_MAX) {
		ret = quota_account_charge(account, QUOTA_DEADLINES, 1);
		if(ret != 0) goto fail;
		wait->deadline_charged = true;
		ret = wait_operation_participant_attach(&wait->operation,
			&wait->deadline_participant, lease_irq_wait_deadline_detach);
		if(ret != 0) goto fail;
	}
	*out_operation = &wait->operation;
	return 0;
fail:
	(void)wait_operation_complete(&wait->operation, WAIT_RESULT_CANCELED, 0);
	wait_operation_put(&wait->operation);
	return ret;
}

static int lease_irq_wait_attach_locked(device_lease_t *lease,
		wait_operation_t *operation, uint64_t since_sequence) {
	if(!lease || !operation || lease->slot >= DEVICE_LEASE_SLOTS)
		return -EINVAL;
	if(!lease->used || lease->state != 4) return -EKEYREVOKED;
	/* 中断先到、等待后到：不挂等待，让调用者按条件满足返回。 */
	if(lease->irq_sequence != since_sequence) return 1;
	if(g_lease_irq_waiters[lease->slot]) return -EBUSY;
	device_lease_irq_wait_t *wait = container_of(operation,
		device_lease_irq_wait_t, operation);
	wait->slot = lease->slot;
	g_lease_irq_waiters[lease->slot] = operation;
	if(wait->deadline_ns != UINT64_MAX) {
		wait->deadline_generation = 1;
		int ret = deadline_attach(&wait->deadline, wait->deadline_ns,
			wait->deadline_generation, lease_irq_wait_deadline_expire, wait);
		if(ret != 0) {
			g_lease_irq_waiters[wait->slot] = NULL;
			wait->slot = DEVICE_LEASE_SLOTS;
			(void)wait_operation_participant_settle(
				&wait->deadline_participant);
			return ret;
		}
	}
	return 0;
}

static int lease_irq_wait_once(process_t *process, device_lease_t *lease,
		uint64_t since_sequence, uint64_t deadline_ns) {
	wait_operation_t *operation = NULL;
	int ret = lease_irq_wait_prepare(process->quota_account,
		deadline_ns, &operation);
	if(ret != 0) return ret;
	ret = sched_wait_operation_install_current(operation);
	if(ret != 0) {
		(void)wait_operation_complete(operation, WAIT_RESULT_CANCELED, 0);
		wait_operation_put(operation);
		return ret;
	}
	unsigned slot = lease->slot;
	irq_flags_t flags = irq_spinlock_acquire(&g_lease_irq_lock);
	if(!lease->used || lease->owner != process || lease->state != 4)
		ret = -EKEYREVOKED;
	else
		ret = lease_irq_wait_attach_locked(lease, operation, since_sequence);
	irq_spinlock_release(&g_lease_irq_lock, flags);
	if(ret != 0) {
		if(ret == 1)
			(void)wait_operation_complete(operation,
				WAIT_RESULT_CONDITION, 0);
		(void)sched_wait_operation_abandon(operation);
		wait_operation_put(operation);
		return ret == 1 ? 0 : ret;
	}
	if(sched_wait_operation_block_current(operation)) sched_yield();
	int32_t detail = 0;
	wait_result_t result = sched_wait_operation_finish_current(operation,
		&detail);
	switch(result) {
		case WAIT_RESULT_CONDITION: ret = 0; break;
		case WAIT_RESULT_TIMEOUT: ret = -ETIMEDOUT; break;
		case WAIT_RESULT_REVOKED:
		case WAIT_RESULT_CLOSED: ret = -EKEYREVOKED; break;
		case WAIT_RESULT_CANCELED:
		case WAIT_RESULT_THREAD_DEATH:
		default: ret = -ECANCELED; break;
	}
	sched_wait_operation_frame_complete(operation);
	if(slot < DEVICE_LEASE_SLOTS) {
		irq_flags_t unlock = irq_spinlock_acquire(&g_lease_irq_lock);
		if(g_lease_irq_waiters[slot] == operation)
			g_lease_irq_waiters[slot] = NULL;
		irq_spinlock_release(&g_lease_irq_lock, unlock);
	}
	return ret;
}

static void lease_irq_signal_waiters(device_lease_t *lease,
		wait_result_t result, int32_t detail) {
	wait_operation_t *operation = NULL;
	irq_flags_t flags = irq_spinlock_acquire(&g_lease_irq_lock);
	if(lease->slot < DEVICE_LEASE_SLOTS) {
		operation = g_lease_irq_waiters[lease->slot];
		if(operation) g_lease_irq_waiters[lease->slot] = NULL;
	}
	irq_spinlock_release(&g_lease_irq_lock, flags);
	if(operation && wait_operation_complete(operation, result, detail))
		(void)sched_wait_operation_wake(operation);
}

static struct intr_regs_frame *lease_irq_handler(
		struct intr_regs_frame *frame, void *data) {
	device_lease_t *lease = data;
	if(!lease) return frame;
	wait_operation_t *operation = NULL;
	irq_flags_t flags = irq_spinlock_acquire(&g_lease_irq_lock);
	lease->irq_sequence++;
	if(lease->slot < DEVICE_LEASE_SLOTS) {
		operation = g_lease_irq_waiters[lease->slot];
		if(operation) g_lease_irq_waiters[lease->slot] = NULL;
	}
	irq_spinlock_release(&g_lease_irq_lock, flags);
	if(operation) {
		if(wait_operation_complete(operation, WAIT_RESULT_CONDITION, 0))
			(void)sched_wait_operation_wake(operation);
	}
	return frame;
}

static int lease_read_command(device_lease_t *lease, uint16_t *out) {
	uint32_t value = pci_read_config_segment(lease->segment, lease->bus,
		lease->device, lease->function, PCI_CONFIG_COMMAND, 2);
	if(value == UINT32_MAX || (value & 0xffffU) == 0xffffU)
		return -EIO;
	*out = (uint16_t)value;
	return 0;
}

static int lease_write_command_verify(device_lease_t *lease, uint16_t command) {
	pci_write_config_segment(lease->segment, lease->bus, lease->device,
		lease->function, PCI_CONFIG_COMMAND, command, 2);
	uint32_t readback = pci_read_config_segment(lease->segment, lease->bus,
		lease->device, lease->function, PCI_CONFIG_COMMAND, 2);
	if(readback == UINT32_MAX || (readback & 0xffffU) == 0xffffU
			|| (uint16_t)readback != command)
		return -EIO;
	return 0;
}

int64_t device_lease_open_syscall(process_t *process, uint64_t bdf) {
	if(!process || !process->root_occupant) return -EPERM;
	uint16_t segment = (uint16_t)(bdf >> 32);
	uint8_t bus = (uint8_t)(bdf >> 16);
	uint8_t device = (uint8_t)(bdf >> 8);
	uint8_t function = (uint8_t)bdf;
	if(segment != 0 || bus != 0 || device >= 32U || function >= 8U)
		return -EINVAL;
	if(vtd_runtime_state() != VTD_RUNTIME_ACTIVE)
		return -EINVAL;
	const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
	if(!plan || !plan->requester_audit_deferred || plan->requester_count != 0)
		return -EINVAL;
	uint32_t id = pci_read_config_segment(segment, bus, device, function,
		0x00, 4);
	if(id == UINT32_MAX || (uint16_t)id == 0xffffU) return -ENODEV;
	uint16_t command = 0;
	device_lease_t probe = {0};
	probe.segment = segment;
	probe.bus = bus;
	probe.device = device;
	probe.function = function;
	int ret = lease_read_command(&probe, &command);
	if(ret != 0) return ret;
	uint16_t wanted = (uint16_t)((command | PCI_COMMAND_MEMORY_SPACE)
		& ~PCI_COMMAND_BUS_MASTER);
	ret = lease_write_command_verify(&probe, wanted);
	if(ret != 0) return ret;
	uint32_t bar_lo = pci_read_config_segment(segment, bus, device, function,
		PCI_CONFIG_BAR0, 4);
	uint32_t bar_hi = pci_read_config_segment(segment, bus, device, function,
		PCI_CONFIG_BAR0 + 4U, 4);
	if(bar_lo == UINT32_MAX || bar_hi == UINT32_MAX) return -EIO;
	if((bar_lo & 1U) != 0
			|| ((bar_lo & 0x6U) != 0x4U))
		return -ENOTSUP;
	uintptr_t bar0 = (uintptr_t)(bar_lo & ~0x0fU)
		| ((uintptr_t)bar_hi << 32);
	if(bar0 == 0 || (bar0 & 0xfffU) != 0
			|| bar0 > UINTPTR_MAX - DEVICE_LEASE_BAR0_BYTES)
		return -EIO;
	uintptr_t uc = 0;
	ret = paging_direct_map_set_uc(bar0, DEVICE_LEASE_BAR0_BYTES, &uc);
	if(ret != 0)
		return ret;
	vtd_requester_audit_t audit;
	ret = vtd_requester_audit_with_rmrr(0, 0, device, function, &audit);
	if(ret != 0)
		return ret;
	if(audit.requester_id != (uint16_t)(((uint16_t)device << 3) | function)
			|| audit.topology_generation != plan->topology_generation)
		return -EIO;

	device_lease_t *lease = NULL;
	for(unsigned i = 0; i < DEVICE_LEASE_SLOTS; ++i) {
		if(!g_leases[i].used) { lease = &g_leases[i]; break; }
	}
	if(!lease) return -ENOSPC;
	memset(lease, 0, sizeof(*lease));
	lease->generation = ++g_lease_generation;
	if(lease->generation == 0) lease->generation = ++g_lease_generation;
	lease->slot = (unsigned)(lease - g_leases);
	g_lease_irq_waiters[lease->slot] = NULL;
	lease->owner = process;
	lease->segment = segment;
	lease->bus = bus;
	lease->device = device;
	lease->function = function;
	lease->requester = audit.requester_id;
	lease->bar0_phys = bar0;
	lease->bar0_uc = uc;
	lease->bar0_length = DEVICE_LEASE_BAR0_BYTES;
	lease->audit = audit;
	lease->pci_ops = (device_irq_route_msix_pci_ops_t) {
		.read_config = lease_pci_read_config,
		.write_config = lease_pci_write_config,
		.read_table = lease_pci_read_table,
		.write_table = lease_pci_write_table,
		.context = lease,
	};
	vtd_allowing_backend_t backend;
	ret = vtd_runtime_allowing_runtime_init(&lease->runtime, plan,
		audit.unit_index, &backend);
	if(ret != 0)
		return ret;
	vtd_table_page_allocator_t allocator = vtd_table_page_allocator();
	ret = vtd_allowing_domain_init(&lease->domain, &g_allowing_domain_pool, plan,
		audit.unit_index, UINT64_C(0x4c45415345) ^ lease->generation,
		&allocator, &backend);
	if(ret != 0)
		return ret;
	lease->domain_ready = true;
	uint64_t domain_generation = UINT64_C(0x4c45415345) ^ lease->generation;
	for(uint8_t i = 0; i < audit.rmrr_count; i++) {
		uint64_t base = audit.rmrrs[i].base;
		uint64_t limit = audit.rmrrs[i].limit;
		for(;;) {
			ret = vtd_allowing_domain_map(&lease->domain, base, (uintptr_t)base,
				DMA_IOVA_DIR_BIDIRECTIONAL, domain_generation);
			if(ret != 0) {
				(void)vtd_allowing_domain_destroy(&lease->domain,
					domain_generation);
				memset(lease, 0, sizeof(*lease));
				return ret;
			}
			if(base > limit - 4096U) break;
			base += 4096U;
		}
	}
	lease->used = true;
	lease->state = 1;
	return (int64_t)lease_handle_value((unsigned)(lease - g_leases),
		lease->generation);
}

int64_t device_lease_dma_role_syscall(process_t *process, uint64_t lease_handle,
		uint64_t role, uint64_t direction, uint64_t length,
		uintptr_t user_result) {
	device_lease_t *lease = lease_from_handle(process, lease_handle);
	if(!lease) return -EINVAL;
	if(lease->state != 1) return -EPERM;
	if(role >= DEVICE_LEASE_MAX_ROLES || length != DEVICE_LEASE_ROLE_BYTES)
		return -EINVAL;
	if(direction < ZERO_EXPERIMENTAL_DEVICE_LEASE_DIR_TO_DEVICE
			|| direction > ZERO_EXPERIMENTAL_DEVICE_LEASE_DIR_BIDIRECTIONAL)
		return -EINVAL;
	if(!user_result || (user_result & 7U) != 0) return -EINVAL;
	if(lease->roles[role].used) return -EEXIST;
	uint64_t iova = DEVICE_LEASE_IOVA_BASE + role * DEVICE_LEASE_ROLE_BYTES;
	if(iova >= UINT32_MAX || iova + DEVICE_LEASE_ROLE_BYTES > UINT32_MAX)
		return -ERANGE;

	uint64_t generation = UINT64_C(0x4c45415345) ^ lease->generation;
	memory_object_t *object = NULL;
	int ret = memory_object_create(DEVICE_LEASE_ROLE_BYTES, &object);
	if(ret != 0) return ret;
	ret = memory_object_charge_account(object, process->quota_account);
	if(ret != 0) {
		memory_object_destroy(object);
		return ret;
	}
	ret = memory_object_commit(object);
	if(ret != 0) {
		memory_object_destroy(object);
		return ret;
	}
	page_t *page = memory_object_page_at(object, 0);
	if(!page) {
		memory_object_destroy(object);
		return -EIO;
	}
	uintptr_t physical = pmem_paddr_from_page(page);
	ret = vtd_allowing_domain_map(&lease->domain, iova, physical,
		(dma_iova_direction_t)direction, generation);
	if(ret != 0) {
		memory_object_destroy(object);
		return ret;
	}
	cap_handle_t handle = CAP_HANDLE_INVALID;
	ret = capability_install(&process->capabilities, &object->object,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0, &handle);
	if(ret != 0) {
		(void)vtd_allowing_domain_unmap(&lease->domain, iova, generation);
		memory_object_destroy(object);
		return ret;
	}
	if(!kobject_try_get(&object->object)) {
		/* capability 已持有引用，lease 自己的引用失败不应发生。 */
		kobject_put(&object->object);
		return -EIO;
	}
	/* capability 接管初始引用；lease 保留一份自己的引用。 */
	lease->roles[role] = (device_lease_role_t) {
		.used = true,
		.direction = (dma_iova_direction_t)direction,
		.iova = iova,
		.object = object,
	};
	lease->role_count++;
	zero_experimental_device_lease_dma_role_result_t result = {
		.size = sizeof(result),
		.epoch = ZERO_EXPERIMENTAL_DEVICE_LEASE_ABI_EPOCH,
		.flags = 0,
		.memory_handle = handle,
		.iova = iova,
		.reserved = 0,
	};
	ret = copy_to_user((void *)user_result, &result, sizeof(result));
	if(ret != 0) {
		lease->roles[role].used = false;
		lease->role_count--;
		(void)vtd_allowing_domain_unmap(&lease->domain, iova, generation);
		kobject_put(&object->object);
		return ret;
	}
	/* 释放 creation 的初始引用，保留 lease 的引用。 */
	kobject_put(&object->object);
	return 0;
}

int64_t device_lease_allow_syscall(process_t *process, uint64_t lease_handle) {
	device_lease_t *lease = lease_from_handle(process, lease_handle);
	if(!lease) return -EINVAL;
	if(lease->state != 1) return -EPERM;
	int ret = vtd_allowing_domain_attach(&lease->domain,
		lease->audit.requester_id, &lease->audit,
		UINT64_C(0x4c45415345) ^ lease->generation);
	if(ret != 0) return ret;
	ret = vtd_allowing_domain_allow(&lease->domain,
		UINT64_C(0x4c45415345) ^ lease->generation);
	if(ret != 0) return ret;
	int retire_ret = vtd_boot_rmrr_retire(lease->domain.unit,
		lease->audit.requester_id, &lease->domain.backend);
	if(retire_ret != 0)
		printk("device_lease: boot rmrr retire failed lease=%u error=%d\n",
			lease->slot, retire_ret);
	lease->state = 2;
	return 0;
}

int64_t device_lease_msix_route_syscall(process_t *process,
		uint64_t lease_handle) {
	device_lease_t *lease = lease_from_handle(process, lease_handle);
	if(!lease) return -EINVAL;
	if(lease->state != 2) return -EPERM;
	if(lease->route_ready) return -EALREADY;
	device_irq_route_msix_pci_address_t address = {
		.segment = lease->segment,
		.bus = lease->bus,
		.device = lease->device,
		.function = lease->function,
	};
	device_irq_route_msix_pci_cap_t cap;
	int ret = device_irq_route_msix_pci_discover(&lease->pci_ops, &address,
		0, lease->bar0_length, &cap);
	bool use_msi = false;
	if(ret == -ENODEV) {
		lease->msi_address = (device_irq_route_msi_pci_address_t) {
			.segment = lease->segment,
			.bus = lease->bus,
			.device = lease->device,
			.function = lease->function,
		};
		ret = device_irq_route_msi_pci_discover(&lease->pci_ops,
			&lease->msi_address, &lease->msi_cap);
		if(ret != 0) return ret;
		use_msi = true;
	} else if(ret != 0) return ret;
	if(!use_msi && cap.table_size == 0) return -ENODEV;

	uint8_t vector = 0;
	ret = external_vector_allocate(&vector);
	if(ret != 0) return ret;
	lease->vector = vector;
	lease->vector_allocated = true;
	vtd_fault_msi_t msi;
	ret = vtd_fault_msi_build(apic_get_self_id(), vector, &msi);
	if(ret != 0) goto fail;

	if(use_msi) {
		ret = device_irq_route_msi_pci_install_masked(&lease->pci_ops,
			&lease->msi_address, &lease->msi_cap,
			msi.address, msi.data);
		if(ret != 0) goto fail;
		lease->msi_route = true;
		lease->route_ready = true;
		ret = intr_register_handler(vector, lease_irq_handler, lease);
		if(ret != 0) goto fail;
		lease->handler_installed = true;
		lease->state = 3;
		return 0;
	}

	lease->msix_backend = (device_lease_msix_backend_t) {
		.lease = lease,
		.address = address,
		.cap = cap,
	};
	lease->msi_route = false;
	device_irq_route_msix_identity_t identity = {
		.segment = lease->segment,
		.bus = lease->bus,
		.device = lease->device,
		.function = lease->function,
		.table_entry = 0,
	};
	ret = device_irq_route_msix_acquire(&lease->route,
		&g_lease_msix_ops, &lease->msix_backend, &identity, vector,
		msi.address, msi.data, UINT64_C(0x4c45415345) ^ lease->generation);
	if(ret != 0) goto fail;
	lease->route_ready = true;
	ret = device_irq_route_msix_install_masked(&lease->route);
	if(ret != 0) goto fail;
	ret = intr_register_handler(vector, lease_irq_handler, lease);
	if(ret != 0) goto fail;
	lease->handler_installed = true;
	bool verified = false;
	ret = device_irq_route_msix_pci_set_enabled(&lease->pci_ops, &address,
		&cap, true, &verified);
	if(ret != 0 || !verified) {
		ret = ret != 0 ? ret : -EIO;
		goto fail;
	}
	lease->msix_enabled = true;
	lease->state = 3;
	return 0;
fail:
	if(lease->handler_installed) {
		(void)irq_unregister(lease->vector, lease_irq_handler, lease);
		lease->handler_installed = false;
	}
	if(lease->route_ready) {
		if(lease->msi_route) {
			bool verified = false;
			(void)device_irq_route_msi_pci_set_enabled(&lease->pci_ops,
				&lease->msi_address, &lease->msi_cap, false,
				&verified);
			(void)device_irq_route_msi_pci_clear(&lease->pci_ops,
				&lease->msi_address, &lease->msi_cap);
			lease->msi_route = false;
		} else {
			(void)device_irq_route_msix_revoke(&lease->route);
		}
		lease->route_ready = false;
	}
	if(lease->vector_allocated) {
		(void)external_vector_retire(lease->vector);
		lease->vector_allocated = false;
	}
	return ret;
}

int64_t device_lease_arm_syscall(process_t *process, uint64_t lease_handle) {
	device_lease_t *lease = lease_from_handle(process, lease_handle);
	if(!lease) return -EINVAL;
	if(lease->state != 2 && lease->state != 3) return -EPERM;
	uint16_t command = 0;
	int ret = lease_read_command(lease, &command);
	if(ret != 0) return ret;
	command |= PCI_COMMAND_BUS_MASTER | PCI_COMMAND_MEMORY_SPACE;
	ret = lease_write_command_verify(lease, command);
	if(ret != 0) return ret;
	lease->bus_master = true;
	if(lease->route_ready) {
		if(lease->msi_route) {
			bool verified = false;
			ret = device_irq_route_msi_pci_set_enabled(&lease->pci_ops,
				&lease->msi_address, &lease->msi_cap, true,
				&verified);
			if(ret != 0 || !verified)
				return ret != 0 ? ret : -EIO;
		} else {
			ret = device_irq_route_msix_unmask(&lease->route);
			if(ret != 0) return ret;
		}
	}
	lease->state = 4;
	return 0;
}

static int device_lease_revoke_internal(device_lease_t *lease) {
	if(!lease) return -EINVAL;
	/* 撤销开始时先唤醒等待者；之后不再有新的等待能挂到该 lease。 */
	lease_irq_signal_waiters(lease, WAIT_RESULT_REVOKED, 0);
	uint64_t generation = UINT64_C(0x4c45415345) ^ lease->generation;
	if(lease->route_ready) {
		if(lease->msi_route) {
			bool verified = false;
			int disable_ret = device_irq_route_msi_pci_set_enabled(
				&lease->pci_ops, &lease->msi_address, &lease->msi_cap,
				false, &verified);
			if(disable_ret != 0 || !verified)
				return disable_ret != 0 ? disable_ret : -EIO;
		} else {
			int ret = device_irq_route_msix_mask(&lease->route);
			if(ret != 0) return ret;
		}
		if(lease->handler_installed) {
			uint64_t started = clocksource_ns();
			for(;;) {
				int unregister_ret = irq_unregister(lease->vector,
					lease_irq_handler, lease);
				if(unregister_ret == 0) {
					lease->handler_installed = false;
					break;
				}
				if(unregister_ret != -EBUSY
						|| clocksource_ns() - started
							> UINT64_C(2000000000))
					return unregister_ret;
				asm volatile("pause" ::: "memory");
			}
		}
		if(lease->msi_route) {
			int revoke_ret = device_irq_route_msi_pci_clear(&lease->pci_ops,
				&lease->msi_address, &lease->msi_cap);
			if(revoke_ret != 0) return revoke_ret;
			lease->msi_route = false;
			lease->route_ready = false;
		} else {
			int revoke_ret = device_irq_route_msix_revoke(&lease->route);
			if(revoke_ret != 0) return revoke_ret;
			lease->route_ready = false;
			if(lease->msix_enabled) {
				bool verified = false;
				int disable_ret = device_irq_route_msix_pci_set_enabled(
					&lease->pci_ops, &lease->msix_backend.address,
					&lease->msix_backend.cap, false, &verified);
				if(disable_ret != 0 || !verified)
					return disable_ret != 0 ? disable_ret : -EIO;
				lease->msix_enabled = false;
			}
		}
	}
	if(lease->vector_allocated && !lease->handler_installed) {
		int ret = external_vector_retire(lease->vector);
		if(ret != 0) return ret;
		lease->vector_allocated = false;
	}
	if(lease->bus_master) {
		uint16_t command = 0;
		int ret = lease_read_command(lease, &command);
		if(ret != 0) return ret;
		command &= (uint16_t)~PCI_COMMAND_BUS_MASTER;
		ret = lease_write_command_verify(lease, command);
		if(ret != 0) return ret;
		lease->bus_master = false;
	}
	if(lease->domain_ready) {
		if(vtd_allowing_domain_state(&lease->domain)
				== VTD_ALLOWING_DOMAIN_ALLOWING) {
			int ret = vtd_allowing_domain_block(&lease->domain,
				generation);
			if(ret != 0) return ret;
		}
		if(vtd_allowing_domain_requester_count(&lease->domain) != 0) {
			int ret = vtd_allowing_domain_detach(&lease->domain,
				lease->audit.requester_id, generation);
			if(ret != 0) return ret;
		}
		for(unsigned i = 0; i < DEVICE_LEASE_MAX_ROLES; ++i) {
			if(!lease->roles[i].used) continue;
			int ret = vtd_allowing_domain_unmap(&lease->domain,
				lease->roles[i].iova, generation);
			if(ret != 0) return ret;
		}
		if(vtd_allowing_domain_state(&lease->domain)
				!= VTD_ALLOWING_DOMAIN_QUARANTINED) {
			int ret = vtd_allowing_domain_destroy(&lease->domain,
				generation);
			if(ret != 0) return ret;
		}
		lease->domain_ready = false;
	}
	for(unsigned i = 0; i < DEVICE_LEASE_MAX_ROLES; ++i) {
		if(!lease->roles[i].used) continue;
		kobject_put(&lease->roles[i].object->object);
		lease->roles[i].used = false;
	}
	lease->role_count = 0;
	memset(lease, 0, sizeof(*lease));
	return 0;
}

int64_t device_lease_revoke_syscall(process_t *process, uint64_t lease_handle) {
	device_lease_t *lease = lease_from_handle(process, lease_handle);
	if(!lease) return -EINVAL;
	return device_lease_revoke_internal(lease);
}

int64_t device_lease_wait_irq_syscall(process_t *process, uint64_t lease_handle,
		uint64_t since_sequence, uint64_t deadline_ns, uint64_t flags,
		uintptr_t user_event) {
	if(!process || !user_event || (user_event & 7U) != 0) return -EINVAL;
	if((flags & ~(uint64_t)ZERO_EXPERIMENTAL_DEVICE_LEASE_WAIT_IRQ_NONBLOCK) != 0)
		return -EINVAL;
	bool nonblock = (flags
		& ZERO_EXPERIMENTAL_DEVICE_LEASE_WAIT_IRQ_NONBLOCK) != 0;
	if(nonblock && deadline_ns != 0) return -EINVAL;
	device_lease_t *lease = lease_from_handle(process, lease_handle);
	if(!lease) return -EINVAL;
	if(lease->state != 4) return -EPERM;
	for(;;) {
		bool valid = false;
		uint64_t sequence = 0;
		irq_flags_t irq_flags = irq_spinlock_acquire(&g_lease_irq_lock);
		valid = lease->used && lease->owner == process
			&& lease->state == 4;
		sequence = lease->irq_sequence;
		irq_spinlock_release(&g_lease_irq_lock, irq_flags);
		if(!valid) return -EKEYREVOKED;
		if(sequence != since_sequence) {
			zero_experimental_device_lease_irq_event_t event = {
				.size = sizeof(event),
				.epoch = ZERO_EXPERIMENTAL_DEVICE_LEASE_ABI_EPOCH,
				.flags = 0,
				.sequence = sequence,
				.reserved = 0,
			};
			int ret = copy_to_user((void *)user_event, &event,
				sizeof(event));
			return ret != 0 ? ret : 0;
		}
		if(nonblock) return -EAGAIN;
		if(deadline_ns != UINT64_MAX && clocksource_ns() >= deadline_ns)
			return -ETIMEDOUT;
		int ret = lease_irq_wait_once(process, lease, since_sequence,
			deadline_ns);
		if(ret != 0) return ret;
	}
}

void device_lease_process_exit(process_t *process) {
	if(!process) return;
	for(unsigned i = 0; i < DEVICE_LEASE_SLOTS; ++i) {
		device_lease_t *lease = &g_leases[i];
		if(!lease->used || lease->owner != process) continue;
		int ret = device_lease_revoke_internal(lease);
		if(ret != 0) {
			/* finalizer 不能释放仍然映射/占用的资源：保留 lease 并断掉 owner，
			 * 让后续负责 recover 的人能看出来它变成了 quarantine 态。 */
			printk("device-lease: orphan cleanup failed slot=%u error=%d\n",
				i, ret);
			lease->owner = NULL;
		}
	}
}
#endif
