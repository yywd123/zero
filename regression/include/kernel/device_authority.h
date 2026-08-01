#pragma once

#if !ZERO_DEVICE_V1_REGRESSION
#error "Device V1 authority is available only to dedicated regression targets"
#endif

#include <kernel/capability.h>
#include <service/device_v1.h>
#include <zero/device_v1/abi.h>

struct process;
typedef struct device_authority_claim device_authority_claim_t;
typedef struct device_resource device_resource_t;
typedef struct device_mmio_mapping device_mmio_mapping_t;

void device_authority_init(void);
int device_authority_manager_install(struct process *process,
	cap_handle_t *out_handle);
int device_authority_snapshot(device_v1_snapshot_t *out_snapshot);
int device_authority_claim_propose(struct process *owner,
	const device_v1_identity_t *device_identity, uint64_t manager_authority,
	uint64_t now_ns, uint64_t expiry_ns,
	device_v1_claim_proposal_t *out_proposal);
int device_authority_claim_accept(struct process *installer,
	struct process *owner, const device_v1_claim_proposal_t *proposal,
	uint64_t manager_authority, uint64_t now_ns, uint64_t rights,
	uint32_t capability_flags, cap_handle_t *out_handle);
int device_resource_derive(struct process *installer,
	device_authority_claim_t *claim,
	const device_v1_resource_authority_t *request, uint64_t rights,
	uint32_t capability_flags, cap_handle_t *out_handle);
int device_authority_claim_revoke(device_authority_claim_t *claim);
int device_mmio_map(struct process *process, device_resource_t *resource,
	uintptr_t resource_offset, size_t length, uintptr_t vaddr,
	uint32_t protections, uint64_t rights, uint32_t capability_flags,
	cap_handle_t *out_handle);
int device_mmio_unmap(device_mmio_mapping_t *mapping);
void device_authority_reap(size_t budget);

int device_authority_snapshot_syscall(struct process *process,
	cap_handle_t manager, uintptr_t user_descriptor);
int device_authority_propose_syscall(struct process *process,
	cap_handle_t manager, uintptr_t user_descriptor);
int64_t device_authority_accept_syscall(struct process *process,
	cap_handle_t manager, uintptr_t user_descriptor);
int64_t device_resource_derive_syscall(struct process *process,
	cap_handle_t claim, uintptr_t user_descriptor);
int device_authority_revoke_syscall(struct process *process,
	cap_handle_t claim);
int64_t device_mmio_map_syscall(struct process *process,
	cap_handle_t resource, uintptr_t user_descriptor);
int device_mmio_unmap_syscall(struct process *process, cap_handle_t mapping);

int device_irq_arm_syscall(struct process *process, cap_handle_t resource,
	uint64_t acknowledged_sequence);
int device_irq_wait_syscall(struct process *process, cap_handle_t resource,
	uintptr_t user_descriptor);
int device_irq_ack_and_unmask_syscall(struct process *process,
	cap_handle_t resource, uint64_t sequence);
int device_irq_mask_syscall(struct process *process, cap_handle_t resource);
int64_t device_pio_read_syscall(struct process *process, cap_handle_t resource,
	uint64_t offset, uint32_t width);
int device_pio_write_syscall(struct process *process, cap_handle_t resource,
	uint64_t offset, uint32_t width, uint32_t value);
