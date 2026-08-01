#pragma once

#if !ZERO_DEVICE_V1_REGRESSION
#error "Device V1 ABI is available only to dedicated regression targets"
#endif

#define SPAWN_OBJECT_SYNTHETIC_DEVICE_MANAGER 8U
#define SPAWN_OBJECT_SYNTHETIC_DEVICE_CLAIM 9U
#define SPAWN_OBJECT_SYNTHETIC_DEVICE_RESOURCE 10U
#define SPAWN_OBJECT_DEVICE_IRQ_RESOURCE 14U

#include <zero/abi.h>

#define CAP_RIGHT_SYNTHETIC_READ ZERO_ABI_BIT(43)
#define CAP_RIGHT_SYNTHETIC_WRITE ZERO_ABI_BIT(44)
#define CAP_RIGHT_SYNTHETIC_WAIT ZERO_ABI_BIT(45)
#define CAP_RIGHT_SYNTHETIC_ACK ZERO_ABI_BIT(46)
#define CAP_RIGHT_SYNTHETIC_MANAGER_SNAPSHOT ZERO_ABI_BIT(47)
#define CAP_RIGHT_SYNTHETIC_MANAGER_PROPOSE ZERO_ABI_BIT(48)
#define CAP_RIGHT_SYNTHETIC_MANAGER_ACCEPT ZERO_ABI_BIT(49)
#define CAP_RIGHT_SYNTHETIC_CLAIM_DERIVE ZERO_ABI_BIT(50)
#define CAP_RIGHT_SYNTHETIC_CLAIM_REVOKE ZERO_ABI_BIT(51)
#define CAP_RIGHT_DEVICE_PIO_READ ZERO_ABI_BIT(52)
#define CAP_RIGHT_DEVICE_PIO_WRITE ZERO_ABI_BIT(53)
#define CAP_RIGHT_DEVICE_MMIO_MAP ZERO_ABI_BIT(54)
#define CAP_RIGHT_DEVICE_MMIO_UNMAP ZERO_ABI_BIT(55)
#define CAP_RIGHT_DEVICE_IRQ_ARM ZERO_ABI_BIT(56)
#define CAP_RIGHT_DEVICE_IRQ_WAIT ZERO_ABI_BIT(57)
#define CAP_RIGHT_DEVICE_IRQ_ACK_AND_UNMASK ZERO_ABI_BIT(58)
#define CAP_RIGHT_DEVICE_IRQ_MASK ZERO_ABI_BIT(59)

#define CAP_RIGHT_SYNTHETIC_DEVICE_ALL \
	(CAP_RIGHT_SYNTHETIC_READ | CAP_RIGHT_SYNTHETIC_WRITE \
		| CAP_RIGHT_SYNTHETIC_WAIT | CAP_RIGHT_SYNTHETIC_ACK \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_SYNTHETIC_MANAGER_ALL \
	(CAP_RIGHT_SYNTHETIC_MANAGER_SNAPSHOT \
		| CAP_RIGHT_SYNTHETIC_MANAGER_PROPOSE \
		| CAP_RIGHT_SYNTHETIC_MANAGER_ACCEPT | CAP_RIGHT_DUPLICATE \
		| CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE)
#define CAP_RIGHT_SYNTHETIC_CLAIM_ALL \
	(CAP_RIGHT_SYNTHETIC_CLAIM_DERIVE | CAP_RIGHT_SYNTHETIC_CLAIM_REVOKE \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_DEVICE_MMIO_RESOURCE_ALL \
	(CAP_RIGHT_DEVICE_MMIO_MAP | CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER \
		| CAP_RIGHT_CLOSE | CAP_RIGHT_REVOKE)
#define CAP_RIGHT_DEVICE_MMIO_MAPPING_ALL \
	(CAP_RIGHT_DEVICE_MMIO_UNMAP | CAP_RIGHT_CLOSE)
#define CAP_RIGHT_DEVICE_PIO_ALL \
	(CAP_RIGHT_DEVICE_PIO_READ | CAP_RIGHT_DEVICE_PIO_WRITE \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)
#define CAP_RIGHT_DEVICE_IRQ_ALL \
	(CAP_RIGHT_DEVICE_IRQ_ARM | CAP_RIGHT_DEVICE_IRQ_WAIT \
		| CAP_RIGHT_DEVICE_IRQ_ACK_AND_UNMASK | CAP_RIGHT_DEVICE_IRQ_MASK \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define SYSCALL_DEVICE_RESOURCE_PIO 1U
#define SYSCALL_DEVICE_RESOURCE_MMIO 2U
#define SYSCALL_DEVICE_RESOURCE_IRQ 3U
#define SYSCALL_DEVICE_RESOURCE_BUS_CONFIG 5U

#define KOBJECT_TYPE_SYNTHETIC_DEVICE_MANAGER 8
#define KOBJECT_TYPE_SYNTHETIC_DEVICE_CLAIM 9
#define KOBJECT_TYPE_SYNTHETIC_DEVICE_RESOURCE 10
#define KOBJECT_TYPE_DEVICE_MMIO_RESOURCE 11
#define KOBJECT_TYPE_DEVICE_MMIO_MAPPING 12
#define KOBJECT_TYPE_SYNTHETIC_DEVICE_PROPOSAL 13
#define KOBJECT_TYPE_DEVICE_IRQ_RESOURCE 14

enum zero_device_v1_regression_syscall_number {
	SYSCALL_SYNTHETIC_DEVICE_SNAPSHOT = 40,
	SYSCALL_SYNTHETIC_DEVICE_PROPOSE = 41,
	SYSCALL_SYNTHETIC_DEVICE_ACCEPT = 42,
	SYSCALL_SYNTHETIC_DEVICE_RESOURCE_DERIVE = 43,
	SYSCALL_SYNTHETIC_DEVICE_READ = 44,
	SYSCALL_SYNTHETIC_DEVICE_WRITE = 45,
	SYSCALL_SYNTHETIC_DEVICE_WAIT = 46,
	SYSCALL_SYNTHETIC_DEVICE_ACK = 47,
	SYSCALL_SYNTHETIC_DEVICE_REVOKE = 48,
	SYSCALL_DEVICE_PIO_READ = 49,
	SYSCALL_DEVICE_PIO_WRITE = 50,
	SYSCALL_DEVICE_MMIO_MAP = 51,
	SYSCALL_DEVICE_MMIO_UNMAP = 52,
	SYSCALL_DEVICE_IRQ_ARM = 53,
	SYSCALL_DEVICE_IRQ_WAIT = 54,
	SYSCALL_DEVICE_IRQ_ACK_AND_UNMASK = 55,
	SYSCALL_DEVICE_IRQ_MASK = 56,
};

typedef struct syscall_synthetic_device_identity {
	uint8_t bytes[16];
} syscall_synthetic_device_identity_t;
typedef struct syscall_synthetic_device_group_member {
	syscall_synthetic_device_identity_t identity;
	uint64_t generation;
	uint32_t reasons;
	uint32_t reserved;
} syscall_synthetic_device_group_member_t;
#define SYSCALL_SYNTHETIC_DEVICE_MAX_MEMBERS 32U
typedef struct syscall_synthetic_device_proposal {
	uint64_t snapshot_epoch, owner_identity, token_low, expiry_ns, token_high;
	uint16_t member_count, reserved0;
	uint32_t reserved1;
	syscall_synthetic_device_group_member_t members[32];
} syscall_synthetic_device_proposal_t;
typedef struct syscall_synthetic_device_snapshot_descriptor {
	uint32_t size; uint16_t version, flags; uint64_t reserved0, snapshot_epoch;
	syscall_synthetic_device_identity_t device_identity;
	uint64_t device_generation, resource_identity, resource_length, resource_base;
	uint32_t resource_type, resource_rights;
	uint16_t device_index, device_count, resource_index, resource_count;
} syscall_synthetic_device_snapshot_descriptor_t;
#define SYSCALL_SYNTHETIC_DEVICE_SNAPSHOT_DESCRIPTOR_V1_SIZE 88U
typedef struct syscall_synthetic_device_propose_descriptor {
	uint32_t size; uint16_t version, flags; uint64_t owner_process, expiry_ns;
	syscall_synthetic_device_identity_t device_identity;
	uint64_t proposal_handle;
	syscall_synthetic_device_proposal_t proposal;
} syscall_synthetic_device_propose_descriptor_t;
#define SYSCALL_SYNTHETIC_DEVICE_PROPOSE_DESCRIPTOR_V1_SIZE 1120U
typedef struct syscall_synthetic_device_accept_descriptor {
	uint32_t size; uint16_t version, flags; uint64_t owner_process, rights;
	uint32_t capability_flags, reserved0; uint64_t proposal_handle;
} syscall_synthetic_device_accept_descriptor_t;
#define SYSCALL_SYNTHETIC_DEVICE_ACCEPT_DESCRIPTOR_V1_SIZE 40U
typedef struct syscall_synthetic_device_resource_derive_descriptor {
	uint32_t size; uint16_t version, flags;
	syscall_synthetic_device_identity_t device_identity;
	uint64_t resource_identity, offset, length, resource_rights, rights;
	uint32_t capability_flags, reserved0; uint64_t reserved1;
} syscall_synthetic_device_resource_derive_descriptor_t;
#define SYSCALL_SYNTHETIC_DEVICE_RESOURCE_DERIVE_DESCRIPTOR_V1_SIZE 80U
typedef struct syscall_synthetic_device_register_descriptor {
	uint32_t size; uint16_t version, flags;
	uint64_t reserved0, value, notification_sequence;
} syscall_synthetic_device_register_descriptor_t;
#define SYSCALL_SYNTHETIC_DEVICE_REGISTER_DESCRIPTOR_V1_SIZE 32U
#define SYSCALL_SYNTHETIC_DEVICE_WAIT_NONBLOCK ZERO_ABI_BIT(0)
typedef struct syscall_synthetic_device_wait_descriptor {
	uint32_t size; uint16_t version, flags;
	uint64_t reserved0, deadline_ns, wait_token, notification_sequence, reserved1;
} syscall_synthetic_device_wait_descriptor_t;
#define SYSCALL_SYNTHETIC_DEVICE_WAIT_DESCRIPTOR_V1_SIZE 48U
#define SYSCALL_DEVICE_IRQ_WAIT_NONBLOCK ZERO_ABI_BIT(0)
typedef struct syscall_device_irq_wait_descriptor {
	uint32_t size; uint16_t version, flags;
	uint64_t reserved0, deadline_ns, wait_token, sequence, reserved1;
} syscall_device_irq_wait_descriptor_t;
#define SYSCALL_DEVICE_IRQ_WAIT_DESCRIPTOR_V1_SIZE 48U
#define DEVICE_MMIO_PROT_READ ZERO_ABI_BIT(0)
#define DEVICE_MMIO_PROT_WRITE ZERO_ABI_BIT(1)
#define DEVICE_MMIO_PROT_MASK (DEVICE_MMIO_PROT_READ | DEVICE_MMIO_PROT_WRITE)
typedef struct syscall_device_mmio_map_descriptor {
	uint32_t size; uint16_t version, flags;
	uint64_t resource_offset, length, vaddr, protections, rights;
	uint32_t capability_flags, reserved0;
} syscall_device_mmio_map_descriptor_t;
#define SYSCALL_DEVICE_MMIO_MAP_DESCRIPTOR_V1_SIZE 56U

static_assert(sizeof(syscall_synthetic_device_proposal_t) == 1072);
static_assert(sizeof(syscall_synthetic_device_snapshot_descriptor_t) == 88);
static_assert(sizeof(syscall_synthetic_device_propose_descriptor_t) == 1120);
static_assert(sizeof(syscall_synthetic_device_accept_descriptor_t) == 40);
static_assert(sizeof(syscall_synthetic_device_resource_derive_descriptor_t) == 80);
static_assert(sizeof(syscall_synthetic_device_register_descriptor_t) == 32);
static_assert(sizeof(syscall_synthetic_device_wait_descriptor_t) == 48);
static_assert(sizeof(syscall_device_irq_wait_descriptor_t) == 48);
static_assert(sizeof(syscall_device_mmio_map_descriptor_t) == 56);
