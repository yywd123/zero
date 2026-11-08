#pragma once

#include <kernel/device_discovery_object.h>
#include <kernel/device_claim_profile.h>

#define DEVICE_CLAIM_MANIFEST_MAX_INSTALLS \
	(2U + DEVICE_CLAIM_PROFILE_MAX_RESOURCES)
#define DEVICE_CLAIM_MANIFEST_MAX_RECORD_BYTES 16384U

typedef enum {
	DEVICE_CLAIM_BACKEND_NONE,
	DEVICE_CLAIM_BACKEND_COM2_UART,
	DEVICE_CLAIM_BACKEND_PCI_MMIO,
	DEVICE_CLAIM_BACKEND_PS2_KEYBOARD,
} device_claim_backend_kind_t;

typedef struct device_claim_manifest_install {
	uint64_t tag;
	uint64_t resource_key;
	uint64_t rights;
	uint16_t table;
	uint16_t object_kind;
} device_claim_manifest_install_t;

typedef struct device_claim_manifest_resource {
	uint64_t view_resource_key;
	uint64_t output_install_tag;
	zero_experimental_device_proposal_resource_record_t resource;
	union {
		zero_experimental_device_pio_detail_record_t pio;
		zero_experimental_device_mmio_detail_record_t mmio;
		zero_experimental_device_irq_detail_record_t irq;
	} detail;
} device_claim_manifest_resource_t;

typedef struct device_claim_manifest_plan {
	device_claim_backend_kind_t backend_kind;
	zero_experimental_device_identity_t device_identity;
	device_discovery_locator_t device_locator;
	zero_experimental_device_identity_t class_identity;
	uint64_t device_generation;
	uint64_t device_incarnation;
	uint64_t topology_generation;
	device_discovery_private_binding_t private_binding;
	uint16_t resource_count;
	uint16_t install_count;
	uint16_t risk_count;
	zero_experimental_device_proposal_group_member_record_t member;
	device_claim_manifest_resource_t resources[
		DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	device_claim_manifest_install_t installs[
		DEVICE_CLAIM_MANIFEST_MAX_INSTALLS];
	uint32_t record_bytes;
	alignas(8) uint8_t records[DEVICE_CLAIM_MANIFEST_MAX_RECORD_BYTES];
} device_claim_manifest_plan_t;

int device_claim_manifest_build(device_discovery_view_t *view,
	const device_claim_profile_snapshot_t *profile,
	const zero_experimental_device_identity_t *proposal_identity,
	const zero_experimental_device_identity_t *manifest_identity,
	uint64_t target_process_identity, uint64_t expiry_ns,
	device_claim_manifest_plan_t *out_plan);
