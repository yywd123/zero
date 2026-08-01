#pragma once

#if !ZERO_DEVICE_V1_REGRESSION
#error "Device V1 core is available only to dedicated regression targets"
#endif

#define DEVICE_V1_MAX_DEVICES 32U
#define DEVICE_V1_MAX_RESOURCES 8U
#define DEVICE_V1_MAX_DEPENDENCIES 96U
#define DEVICE_V1_MAX_PROPOSALS 8U
#define DEVICE_V1_MAX_CLAIMS 8U
#define DEVICE_V1_ID_BYTES 16U

#define DEVICE_V1_DEPENDENCY_ISOLATION BIT(0)
#define DEVICE_V1_DEPENDENCY_RESET BIT(1)
#define DEVICE_V1_DEPENDENCY_SHARED_RESOURCE BIT(2)
#define DEVICE_V1_DEPENDENCY_MASK (DEVICE_V1_DEPENDENCY_ISOLATION \
	| DEVICE_V1_DEPENDENCY_RESET | DEVICE_V1_DEPENDENCY_SHARED_RESOURCE)

#define DEVICE_V1_RESOURCE_RIGHT_INSPECT BIT(0)
#define DEVICE_V1_RESOURCE_RIGHT_READ BIT(1)
#define DEVICE_V1_RESOURCE_RIGHT_WRITE BIT(2)
#define DEVICE_V1_RESOURCE_RIGHT_BIND BIT(3)
#define DEVICE_V1_RESOURCE_RIGHT_RESET BIT(4)
#define DEVICE_V1_RESOURCE_RIGHT_MASK (DEVICE_V1_RESOURCE_RIGHT_INSPECT \
	| DEVICE_V1_RESOURCE_RIGHT_READ | DEVICE_V1_RESOURCE_RIGHT_WRITE \
	| DEVICE_V1_RESOURCE_RIGHT_BIND | DEVICE_V1_RESOURCE_RIGHT_RESET)

#define DEVICE_V1_CLEANUP_REVOKE_AUTHORITY BIT(0)
#define DEVICE_V1_CLEANUP_UNMAP BIT(1)
#define DEVICE_V1_CLEANUP_DISABLE_ACCESS BIT(2)
#define DEVICE_V1_CLEANUP_MASK_IRQ BIT(3)
#define DEVICE_V1_CLEANUP_RESET BIT(4)

typedef enum device_v1_status {
	DEVICE_V1_OK = 0,
	DEVICE_V1_INVALID_ARGUMENT = 1,
	DEVICE_V1_NOT_FOUND = 2,
	DEVICE_V1_ALREADY_EXISTS = 3,
	DEVICE_V1_RESOURCE_EXHAUSTED = 4,
	DEVICE_V1_STALE = 5,
	DEVICE_V1_TAMPERED = 6,
	DEVICE_V1_EXPIRED = 7,
	DEVICE_V1_ALREADY_CLAIMED = 8,
	DEVICE_V1_NOT_OWNER = 9,
	DEVICE_V1_RIGHTS_EXPANSION = 10,
	DEVICE_V1_RANGE_EXPANSION = 11,
	DEVICE_V1_GENERATION_EXHAUSTED = 12,
	DEVICE_V1_REVOKING = 13,
} device_v1_status_t;

typedef enum device_v1_resource_type {
	DEVICE_V1_RESOURCE_PIO = 1,
	DEVICE_V1_RESOURCE_MMIO = 2,
	DEVICE_V1_RESOURCE_IRQ = 3,
	DEVICE_V1_RESOURCE_DMA_CONSTRAINT = 4,
	DEVICE_V1_RESOURCE_BUS_CONFIG = 5,
	DEVICE_V1_RESOURCE_RESET = 6,
	DEVICE_V1_RESOURCE_POWER = 7,
} device_v1_resource_type_t;

typedef struct device_v1_identity {
	uint8_t bytes[DEVICE_V1_ID_BYTES];
} device_v1_identity_t;

typedef struct device_v1_resource_descriptor {
	uint64_t identity;
	uint64_t base;
	uint64_t length;
	uint64_t rights;
	uint32_t type;
	uint32_t flags;
	uint64_t attributes[2];
} device_v1_resource_descriptor_t;

typedef struct device_v1_snapshot_device {
	device_v1_identity_t identity;
	uint64_t generation;
	uint32_t flags;
	uint16_t resource_count;
	uint16_t reserved;
	device_v1_resource_descriptor_t resources[DEVICE_V1_MAX_RESOURCES];
} device_v1_snapshot_device_t;

typedef struct device_v1_dependency {
	device_v1_identity_t first;
	device_v1_identity_t second;
	uint32_t reasons;
	uint32_t reserved;
} device_v1_dependency_t;

typedef struct device_v1_snapshot {
	uint64_t epoch;
	uint16_t device_count;
	uint16_t dependency_count;
	uint32_t reserved;
	device_v1_snapshot_device_t devices[DEVICE_V1_MAX_DEVICES];
	device_v1_dependency_t dependencies[DEVICE_V1_MAX_DEPENDENCIES];
} device_v1_snapshot_t;

typedef struct device_v1_group_member {
	device_v1_identity_t identity;
	uint64_t generation;
	uint32_t reasons;
	uint32_t reserved;
} device_v1_group_member_t;

typedef struct device_v1_claim_proposal {
	uint64_t snapshot_epoch;
	uint64_t owner_identity;
	uint64_t token_low;
	uint64_t expiry_ns;
	uint64_t token_high;
	uint16_t member_count;
	uint16_t reserved0;
	uint32_t reserved1;
	device_v1_group_member_t members[DEVICE_V1_MAX_DEVICES];
} device_v1_claim_proposal_t;

typedef struct device_v1_claim {
	uint64_t identity;
	uint64_t owner_identity;
	uint64_t manager_authority;
	uint64_t snapshot_epoch;
	uint16_t member_count;
	uint16_t reserved0;
	uint32_t reserved1;
	device_v1_group_member_t members[DEVICE_V1_MAX_DEVICES];
} device_v1_claim_t;

typedef struct device_v1_resource_authority {
	uint64_t claim_identity;
	uint64_t owner_identity;
	device_v1_identity_t device_identity;
	uint64_t device_generation;
	device_v1_resource_descriptor_t resource;
} device_v1_resource_authority_t;

typedef struct device_v1_cleanup_entry {
	device_v1_identity_t device_identity;
	uint64_t previous_generation;
	uint64_t next_generation;
	uint64_t resource_identity;
	uint32_t resource_type;
	uint32_t actions;
} device_v1_cleanup_entry_t;

typedef struct device_v1_cleanup_plan {
	uint64_t claim_identity;
	uint64_t previous_owner_identity;
	uint16_t entry_count;
	uint16_t member_count;
	uint32_t reserved;
	device_v1_cleanup_entry_t entries[
		DEVICE_V1_MAX_DEVICES * DEVICE_V1_MAX_RESOURCES];
} device_v1_cleanup_plan_t;

typedef struct device_v1_proposal_slot {
	device_v1_claim_proposal_t proposal;
	uint64_t manager_authority;
	bool occupied;
} device_v1_proposal_slot_t;

typedef struct device_v1_claim_slot {
	device_v1_claim_t claim;
	bool occupied;
	bool revoking;
} device_v1_claim_slot_t;

typedef struct device_v1_core {
	device_v1_snapshot_t snapshot;
	device_v1_proposal_slot_t proposals[DEVICE_V1_MAX_PROPOSALS];
	device_v1_claim_slot_t claims[DEVICE_V1_MAX_CLAIMS];
	uint64_t token_key[2];
	uint64_t next_token;
	uint64_t next_claim_identity;
} device_v1_core_t;

static_assert(sizeof(device_v1_identity_t) == 16);
static_assert(sizeof(device_v1_resource_descriptor_t) == 56);
static_assert(offsetof(device_v1_resource_descriptor_t, type) == 32);
static_assert(sizeof(device_v1_dependency_t) == 40);
static_assert(sizeof(device_v1_group_member_t) == 32);
static_assert(offsetof(device_v1_claim_proposal_t, members) == 48);
static_assert(offsetof(device_v1_resource_authority_t, resource) == 40);
static_assert(sizeof(device_v1_cleanup_entry_t) == 48);

void device_v1_core_init(device_v1_core_t *core, uint64_t token_key_low,
	uint64_t token_key_high);
device_v1_status_t device_v1_snapshot_replace(device_v1_core_t *core,
	const device_v1_snapshot_t *snapshot);
device_v1_status_t device_v1_snapshot_export(const device_v1_core_t *core,
	device_v1_snapshot_t *out_snapshot);
device_v1_status_t device_v1_claim_propose(device_v1_core_t *core,
	const device_v1_identity_t *requested_device, uint64_t manager_authority,
	uint64_t owner_identity, uint64_t now_ns, uint64_t expiry_ns,
	device_v1_claim_proposal_t *out_proposal);
device_v1_status_t device_v1_claim_accept(device_v1_core_t *core,
	const device_v1_claim_proposal_t *proposal, uint64_t manager_authority,
	uint64_t now_ns, device_v1_claim_t *out_claim);
device_v1_status_t device_v1_claim_cancel(device_v1_core_t *core,
	const device_v1_claim_proposal_t *proposal, uint64_t manager_authority);
device_v1_status_t device_v1_claim_revoke_prepare(device_v1_core_t *core,
	uint64_t claim_identity, uint64_t owner_identity,
	device_v1_cleanup_plan_t *out_plan);
device_v1_status_t device_v1_claim_revoke_commit(device_v1_core_t *core,
	uint64_t claim_identity, uint64_t owner_identity);
device_v1_status_t device_v1_claim_revoke_abort(device_v1_core_t *core,
	uint64_t claim_identity, uint64_t owner_identity);
device_v1_status_t device_v1_driver_dead_prepare(device_v1_core_t *core,
	uint64_t owner_identity, device_v1_cleanup_plan_t *out_plans,
	uint16_t plan_capacity, uint16_t *out_plan_count);
device_v1_status_t device_v1_manager_dead_prepare(device_v1_core_t *core,
	uint64_t manager_authority, device_v1_cleanup_plan_t *out_plans,
	uint16_t plan_capacity, uint16_t *out_plan_count);
device_v1_status_t device_v1_resource_derive(const device_v1_core_t *core,
	uint64_t claim_identity, uint64_t owner_identity,
	const device_v1_identity_t *device_identity, uint64_t resource_identity,
	uint64_t offset, uint64_t length, uint64_t rights,
	device_v1_resource_authority_t *out_authority);
