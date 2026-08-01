#pragma once

#include <zero/experimental/device.h>

#define DEVICE_CLAIM_PROFILE_MAX_BYTES 4096U
#define DEVICE_CLAIM_PROFILE_MAX_RESOURCES 8U

typedef struct device_claim_profile_snapshot {
	zero_experimental_device_identity_t request_identity;
	uint64_t manager_control_install_tag;
	uint64_t target_bundle_install_tag;
	uint16_t resource_count;
	zero_experimental_device_profile_resource_request_record_t
		resources[DEVICE_CLAIM_PROFILE_MAX_RESOURCES];
	uint32_t canonical_bytes;
	alignas(8) uint8_t canonical[DEVICE_CLAIM_PROFILE_MAX_BYTES];
} device_claim_profile_snapshot_t;

int device_claim_profile_parse(const void *records, uint32_t bytes,
	device_claim_profile_snapshot_t *out_profile);
