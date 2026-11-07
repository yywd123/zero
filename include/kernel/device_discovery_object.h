#pragma once

#include <kernel/capability.h>
#include <kernel/kobject.h>
#include <kernel/device_discovery.h>

typedef struct device_discovery_catalog_object {
	kobject_t object;
	device_discovery_domain_t domain;
	capability_dependency_t root_dependency;
	uint32_t root_install_state;
	struct device_claim_transaction *request_transactions[8];
	zero_experimental_device_identity_t request_identities[8];
	bool request_visible[8];
	struct device_claim_authority *committed_claims[8];
	bool claims_live;
	uint8_t pool_slot;
} device_discovery_catalog_object_t;

typedef struct device_discovery_scan_object {
	kobject_t object;
	device_discovery_catalog_object_t *catalog;
	device_discovery_scan_t scan;
	uint8_t pool_slot;
} device_discovery_scan_object_t;

typedef struct device_discovery_view_object {
	kobject_t object;
	device_discovery_catalog_object_t *catalog;
	device_discovery_view_t view;
	uint8_t pool_slot;
} device_discovery_view_object_t;

int device_discovery_catalog_object_create(
	device_discovery_catalog_object_t **out_catalog);
void device_discovery_catalog_object_put(
	device_discovery_catalog_object_t *catalog);
int device_discovery_catalog_object_publish(
	device_discovery_catalog_object_t *catalog,
	const device_discovery_publication_t *publication);
int device_discovery_catalog_object_publish_initial(
	device_discovery_catalog_object_t *catalog,
	const device_discovery_publication_t *publication);
int device_discovery_catalog_object_publish_checked(
	device_discovery_catalog_object_t *catalog,
	const device_discovery_publication_t *publication,
	uint64_t expected_generation);
int device_discovery_scan_object_create(
	device_discovery_catalog_object_t *catalog, bool include_hardware_details,
	device_discovery_scan_object_t **out_scan);
void device_discovery_scan_object_put(device_discovery_scan_object_t *scan);
int device_discovery_view_object_create_empty(
	device_discovery_scan_object_t *scan,
	device_discovery_view_object_t **out_view);
int device_discovery_scan_object_fill_view(device_discovery_scan_object_t *scan,
	device_discovery_view_object_t *view);
int device_discovery_scan_object_finish_view(
	device_discovery_scan_object_t *scan, bool commit);
void device_discovery_view_object_put(device_discovery_view_object_t *view);
int device_discovery_view_object_describe(device_discovery_view_object_t *view,
	uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags);
int device_discovery_view_object_revalidate(
	device_discovery_view_object_t *view);
