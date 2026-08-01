#pragma once

#if !ZERO_DEVICE_V1_REGRESSION
#error "Synthetic Device V1 is available only to dedicated regression targets"
#endif

#include <kernel/capability.h>
#include <kernel/device_test_backend.h>
#include <kernel/device_authority.h>
#include <kernel/intr.h>
#include <kernel/wait.h>
#include <service/device_v1.h>
#include <zero/device_v1/abi.h>
#include <utils/list.h>

#define SYNTHETIC_DEVICE_MAX_WAITERS 64U

struct process;
struct address_space;
struct wait_operation;
struct wait_operation_participant;
typedef device_authority_claim_t synthetic_device_claim_t;
typedef device_resource_t synthetic_device_resource_t;
typedef device_mmio_mapping_t synthetic_device_mapping_t;

typedef struct synthetic_device_waiter {
	list_node_t node;
	synthetic_device_resource_t *resource;
	struct wait_operation *operation;
	struct wait_operation_participant *participant;
	bool attached;
} synthetic_device_waiter_t;

int synthetic_device_read(synthetic_device_resource_t *resource,
	struct process *caller, uint64_t *out_value, uint64_t *out_sequence);
int synthetic_device_write(synthetic_device_resource_t *resource,
	struct process *caller, uint64_t value);
int synthetic_device_notification_probe(synthetic_device_resource_t *resource,
	struct process *caller, uint64_t *out_sequence);
int synthetic_device_ack(synthetic_device_resource_t *resource,
	struct process *caller, uint64_t sequence);
void synthetic_device_waiter_init(synthetic_device_waiter_t *waiter);
/* Returns 0 when attached, 1 when a notification is already pending, or errno. */
int synthetic_device_waiter_attach(synthetic_device_resource_t *resource,
	struct process *caller, synthetic_device_waiter_t *waiter,
	struct wait_operation *operation,
	struct wait_operation_participant *participant);
bool synthetic_device_waiter_try_detach(synthetic_device_waiter_t *waiter);
#ifdef QEMU_INTEGRATION_TEST
void synthetic_device_dump_process_claims(struct process *owner);
#endif

int synthetic_device_read_syscall(struct process *process,
	cap_handle_t handle, uintptr_t user_descriptor);
int synthetic_device_write_syscall(struct process *process,
	cap_handle_t handle, uintptr_t user_descriptor);
int synthetic_device_wait_syscall(struct process *process,
	cap_handle_t handle, uintptr_t user_descriptor);
int synthetic_device_ack_syscall(struct process *process,
	cap_handle_t handle, uint64_t sequence);
#define SYNTHETIC_DEVICE_CLEANUP_GATE_CLOSE 1U
#define SYNTHETIC_DEVICE_CLEANUP_IRQ_UNREGISTER 2U
#define SYNTHETIC_DEVICE_CLEANUP_UART_NEUTRALIZE 3U
#define SYNTHETIC_DEVICE_CLEANUP_WAITER_REVOKE 4U
#define SYNTHETIC_DEVICE_CLEANUP_MMIO_UNMAP 5U
#define SYNTHETIC_DEVICE_CLEANUP_TLB_ACK 6U

#ifdef ZERO_HOST_TEST
void synthetic_device_test_reset(void);
int synthetic_device_test_advance_mmio_publication(uint64_t generation);
int synthetic_device_test_owner_lookup(struct process *process,
	cap_handle_t handle);
int synthetic_device_test_bind_manager(struct process *process,
	cap_handle_t manager, cap_handle_t claim);
int synthetic_device_test_irq_fire(void);
#endif

#if defined(ZERO_HOST_TEST) || defined(QEMU_INTEGRATION_TEST)
int64_t synthetic_device_test_accept_descriptor(struct process *process,
	cap_handle_t manager,
	const syscall_synthetic_device_accept_descriptor_t *descriptor);
int synthetic_device_test_proposal_install(struct process *process,
	cap_handle_t manager, struct process *owner, uint64_t expiry_ns,
	cap_handle_t *out_handle);
#endif
