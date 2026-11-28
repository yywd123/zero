#pragma once

#define PHYSICAL_RESOURCE_REGISTRY_CAPACITY 64U
#define PHYSICAL_RESOURCE_PROTECTED_CAPACITY 256U
#define PHYSICAL_RESOURCE_SUBSCRIBER_CAPACITY 64U

#define PHYSICAL_RESOURCE_FLAG_TEST_ONLY BIT(0)
#define PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE BIT(1)
#define PHYSICAL_RESOURCE_FLAG_DIRECT_MAP_QUARANTINED BIT(2)
#define PHYSICAL_RESOURCE_FLAG_MASK (PHYSICAL_RESOURCE_FLAG_TEST_ONLY \
	| PHYSICAL_RESOURCE_FLAG_NON_DEREFERENCEABLE \
	| PHYSICAL_RESOURCE_FLAG_DIRECT_MAP_QUARANTINED)

#define PHYSICAL_RESOURCE_PROTECTED_RAM BIT(0)
#define PHYSICAL_RESOURCE_PROTECTED_BUDDY BIT(1)
#define PHYSICAL_RESOURCE_PROTECTED_KERNEL BIT(2)
#define PHYSICAL_RESOURCE_PROTECTED_FIRMWARE BIT(3)
#define PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS BIT(4)
#define PHYSICAL_RESOURCE_PROTECTED_MASK (PHYSICAL_RESOURCE_PROTECTED_RAM \
	| PHYSICAL_RESOURCE_PROTECTED_BUDDY \
	| PHYSICAL_RESOURCE_PROTECTED_KERNEL \
	| PHYSICAL_RESOURCE_PROTECTED_FIRMWARE \
	| PHYSICAL_RESOURCE_PROTECTED_DIRECT_MAP_ALIAS)

typedef enum physical_resource_cache_policy {
	PHYSICAL_RESOURCE_CACHE_UC = 1,
	PHYSICAL_RESOURCE_CACHE_WC = 2,
} physical_resource_cache_policy_t;

typedef struct physical_resource_identity {
	uint8_t bytes[16];
} physical_resource_identity_t;

typedef struct physical_resource_mmio_request {
	uint64_t resource_identity;
	uint64_t physical_base;
	uint64_t length;
	uint64_t page_granularity;
	uint32_t cache_policy;
	uint32_t flags;
} physical_resource_mmio_request_t;

typedef struct physical_resource_publication {
	physical_resource_identity_t device_identity;
	uint64_t device_generation;
	uint64_t resource_identity;
	uint64_t physical_base;
	uint64_t length;
	uint64_t page_granularity;
	uint32_t cache_policy;
	uint32_t flags;
} physical_resource_publication_t;

typedef struct physical_resource_claim {
	physical_resource_publication_t publication;
	uint64_t registry_generation;
} physical_resource_claim_t;

typedef struct physical_resource_lease physical_resource_lease_t;
typedef bool (*physical_resource_lease_retain_t)(void *context);
typedef void (*physical_resource_lease_release_t)(void *context);
typedef int (*physical_resource_lease_revoke_t)(void *context,
	const physical_resource_publication_t *pending_publication);

struct physical_resource_lease {
	physical_resource_lease_retain_t retain;
	physical_resource_lease_release_t release;
	physical_resource_lease_revoke_t revoke;
	void *context;
	uint64_t registry_generation;
	uint16_t resource_slot;
	uint16_t subscriber_slot;
	bool active;
	bool notified;
	uint32_t pins;
};

/* Trusted-kernel publication API. It is fixed-capacity and performs no allocation. */
int physical_resource_registry_protect(uint64_t base, uint64_t length,
	uint32_t kinds);
/*
 * 只读查询：range 与任一 protected interval（且 kinds 相交）重叠时返回 -EPERM。
 * 给资源仲裁用——protected 区间是 Kernel/Firmware 独占的，任何"再派发一次"都必须先问过它。
 */
int physical_resource_registry_check_protected(uint64_t base, uint64_t length,
	uint32_t kinds);
int physical_resource_registry_publish(
	const physical_resource_publication_t *publication);
int physical_resource_registry_claim_mmio(
	const physical_resource_identity_t *device_identity,
	uint64_t device_generation,
	const physical_resource_mmio_request_t *request,
	physical_resource_claim_t *out_claim);
int physical_resource_registry_claim_mmio_subscribe(
	const physical_resource_identity_t *device_identity,
	uint64_t device_generation,
	const physical_resource_mmio_request_t *request,
	physical_resource_lease_t *lease, physical_resource_lease_retain_t retain,
	physical_resource_lease_release_t release,
	physical_resource_lease_revoke_t revoke, void *context,
	physical_resource_claim_t *out_claim);
int physical_resource_registry_claim_mmio_range_subscribe(
	uint64_t physical_base, uint64_t length, uint64_t page_granularity,
	uint32_t cache_policy, uint32_t flags, physical_resource_lease_t *lease,
	physical_resource_lease_retain_t retain,
	physical_resource_lease_release_t release,
	physical_resource_lease_revoke_t revoke, void *context,
	physical_resource_claim_t *out_claim);
int physical_resource_registry_claim_mmio_range_subscribe_pinned(
	uint64_t physical_base, uint64_t length, uint64_t page_granularity,
	uint32_t cache_policy, uint32_t flags, physical_resource_lease_t *lease,
	physical_resource_lease_retain_t retain,
	physical_resource_lease_release_t release,
	physical_resource_lease_revoke_t revoke, void *context,
	physical_resource_claim_t *out_claim);
void physical_resource_registry_lease_release(physical_resource_lease_t *lease);
void physical_resource_registry_lease_unpin(physical_resource_lease_t *lease);
int physical_resource_registry_validate_claim(
	const physical_resource_claim_t *claim);

#ifdef ZERO_HOST_TEST
void physical_resource_registry_test_reset(void);
#endif
