#pragma once

#include <zero/experimental/device.h>
#include <utils/atomic.h>
#include <utils/lock.h>

#define DEVICE_DISCOVERY_MAX_DEVICES 16U
#define DEVICE_DISCOVERY_MAX_RESOURCES 8U
#define DEVICE_DISCOVERY_MAX_PROPERTIES 8U
#define DEVICE_DISCOVERY_MAX_SCANS 4U
#define DEVICE_DISCOVERY_MAX_VIEWS 16U
#define DEVICE_DISCOVERY_MAX_RECORD_BYTES 16384U

#define DEVICE_DISCOVERY_PRIVATE_PCI_BINDING BIT(0)
#define DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON BIT(1)
#define DEVICE_DISCOVERY_PRIVATE_FLAG_MASK \
	(DEVICE_DISCOVERY_PRIVATE_PCI_BINDING \
		| DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON)

typedef struct device_discovery_private_binding {
	uint64_t group_generation;
	uint32_t flags;
	uint16_t segment;
	uint16_t requester_id;
	uint16_t group_member_count;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	uint8_t reserved8;
	uint32_t reserved32;
} device_discovery_private_binding_t;

/*
 * Canonical topology core. The domain storage must remain allocated while
 * implementation_refs is nonzero; domain kill ends authority, not storage.
 * Scan/View constructors require fresh caller-owned storage. Public records
 * expose the epoch-1 schema; privileged implementation details stay internal.
 */

typedef enum {
	DEVICE_DISCOVERY_RESOURCE_PIO = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO,
	DEVICE_DISCOVERY_RESOURCE_MMIO = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO,
	DEVICE_DISCOVERY_RESOURCE_IRQ = ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ,
} device_discovery_resource_type_t;

typedef struct device_discovery_property {
	uint32_t namespace_id;
	uint32_t key;
	uint32_t value;
} device_discovery_property_t;

typedef struct device_discovery_detail {
	union {
		struct {
			uint64_t base;
			uint64_t length;
			uint32_t width_mask;
		} pio;
		struct {
			uint64_t physical_base;
			uint64_t length;
			uint64_t page_granularity;
			uint32_t cache_policy;
		} mmio;
		struct {
			uint32_t route_kind;
			uint32_t source;
			uint32_t trigger;
			uint32_t polarity;
		} irq;
	};
} device_discovery_detail_t;

typedef struct device_discovery_resource {
	uint64_t key;
	uint64_t length;
	uint64_t operation_rights;
	uint64_t minimum_granularity;
	uint64_t resource_epoch;
	uint64_t policy0;
	uint64_t policy1;
	uint16_t type;
	uint16_t flags;
	uint32_t policy_flags;
	device_discovery_detail_t detail;
} device_discovery_resource_t;

typedef enum {
	DEVICE_DISCOVERY_LOCATOR_PCI_FUNCTION = 1,
	/* 2 曾用于 LEGACY_IO，已退役，不复用。 */
	DEVICE_DISCOVERY_LOCATOR_FIRMWARE_DEVICE = 3,
} device_discovery_locator_kind_t;

typedef struct device_discovery_locator {
	uint16_t kind;
	uint16_t reserved0;
	uint32_t reserved1;
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	uint8_t pci_reserved;
	uint16_t vendor_id;
	uint16_t device_id;
	uint8_t revision;
	uint8_t class_code;
	uint8_t subclass;
	uint8_t prog_if;
	uint16_t reserved2;
	uint64_t firmware_hid;
	uint32_t firmware_uid;
	uint32_t firmware_flags;
} device_discovery_locator_t;

static inline bool device_discovery_locator_equal(
		const device_discovery_locator_t *left,
		const device_discovery_locator_t *right) {
	return left && right && left->kind == right->kind
		&& left->segment == right->segment
		&& left->bus == right->bus
		&& left->device == right->device
		&& left->function == right->function
		&& left->firmware_hid == right->firmware_hid
		&& left->firmware_uid == right->firmware_uid
		&& left->firmware_flags == right->firmware_flags;
}

typedef struct device_discovery_publication {
	zero_experimental_device_identity_t identity;
	device_discovery_locator_t locator;
	zero_experimental_device_identity_t class_identity;
	uint64_t generation;
	uint64_t topology_generation;
	uint32_t flags;
	uint16_t resource_count;
	uint16_t property_count;
	device_discovery_private_binding_t private_binding;
	device_discovery_property_t properties[DEVICE_DISCOVERY_MAX_PROPERTIES];
	device_discovery_resource_t resources[DEVICE_DISCOVERY_MAX_RESOURCES];
} device_discovery_publication_t;

typedef struct device_discovery_slot {
	device_discovery_publication_t publication;
	uint64_t incarnation;
	uint64_t generation_floor;
	uint64_t publication_ticket;
	bool used;
	bool present;
} device_discovery_slot_t;

typedef struct device_discovery_domain {
	ranked_spinlock_t lock;
	device_discovery_slot_t slots[DEVICE_DISCOVERY_MAX_DEVICES];
	uint64_t next_publication_ticket;
	uint64_t topology_generation;
	uint16_t live_scans;
	uint16_t live_views;
	uint32_t implementation_refs;
	bool live;
	bool publish_in_progress;
} device_discovery_domain_t;

typedef struct device_discovery_scan {
	device_discovery_domain_t *domain;
	uint64_t next_ticket;
	bool end;
	bool open;
	bool include_hardware_details;
	bool next_pending;
	uint64_t pending_ticket;
	uint32_t operation_state;
} device_discovery_scan_t;

typedef struct device_discovery_scan_commit_guard {
	device_discovery_scan_t *scan;
	device_discovery_domain_t *domain;
	irq_flags_t irq_flags;
	bool active;
	bool finished;
} device_discovery_scan_commit_guard_t;

typedef struct device_discovery_view {
	device_discovery_domain_t *domain;
	zero_experimental_device_identity_t identity;
	device_discovery_locator_t locator;
	uint64_t generation;
	uint64_t incarnation;
	uint64_t topology_generation;
	device_discovery_private_binding_t private_binding;
	uint32_t record_bytes;
	bool open;
	uint32_t operation_state;
	alignas(8) uint8_t records[DEVICE_DISCOVERY_MAX_RECORD_BYTES];
} device_discovery_view_t;

void device_discovery_domain_init(device_discovery_domain_t *domain);
void device_discovery_domain_kill(device_discovery_domain_t *domain);
/*
 * Kill must happen first. The owner must also quiesce direct domain operations.
 * True means no child implementation references remain.
 */
bool device_discovery_domain_release(device_discovery_domain_t *domain);
int device_discovery_publish(device_discovery_domain_t *domain,
	const device_discovery_publication_t *publication);
int device_discovery_publish_initial(device_discovery_domain_t *domain,
	const device_discovery_publication_t *publication);
int device_discovery_publish_checked(device_discovery_domain_t *domain,
	const device_discovery_publication_t *publication,
	uint64_t expected_generation);
int device_discovery_remove(device_discovery_domain_t *domain,
	const device_discovery_locator_t *locator);
/* include_hardware_details must be derived from validated catalog authority. */
int device_discovery_scan_open(device_discovery_domain_t *domain,
	bool include_hardware_details, device_discovery_scan_t *scan);
/* False means an entered operation is draining; retry without freeing storage. */
bool device_discovery_scan_close(device_discovery_scan_t *scan);
int device_discovery_scan_next(device_discovery_scan_t *scan,
	device_discovery_view_t *view);
/* Returns 1 when an item is currently available, 0 after freezing terminal END. */
int device_discovery_scan_probe_next(device_discovery_scan_t *scan);
int device_discovery_scan_prepare_next(device_discovery_scan_t *scan,
	device_discovery_view_t *view);
int device_discovery_scan_finish_next(device_discovery_scan_t *scan,
	bool commit);
int device_discovery_scan_commit_acquire(device_discovery_scan_t *scan,
	device_discovery_scan_commit_guard_t *guard);
void device_discovery_scan_commit_finish(
	device_discovery_scan_commit_guard_t *guard, bool commit);
void device_discovery_scan_commit_release(
	device_discovery_scan_commit_guard_t *guard);
/* False means an entered operation is draining; retry without freeing storage. */
bool device_discovery_view_close(device_discovery_view_t *view);
int device_discovery_view_describe(device_discovery_view_t *view,
	uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags);
int device_discovery_view_revalidate(device_discovery_view_t *view);
int device_discovery_snapshot_revalidate(device_discovery_domain_t *domain,
	const device_discovery_locator_t *locator, uint64_t generation,
	uint64_t incarnation, uint64_t topology_generation,
	const device_discovery_private_binding_t *private_binding);
