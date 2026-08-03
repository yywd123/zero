#pragma once

#include <kernel/device_claim_manifest.h>
#include <kernel/device_discovery.h>

typedef struct device_claim_authority device_claim_authority_t;
typedef struct device_claim_staged_resources device_claim_staged_resources_t;

typedef struct device_claim_profile_backend {
	device_claim_backend_kind_t kind;
	int (*prepare)(device_claim_authority_t *claim,
		const device_claim_staged_resources_t *resources);
	int (*quiesce)(device_claim_authority_t *claim);
} device_claim_profile_backend_t;

int device_claim_profile_select(
	const device_discovery_publication_t *publication,
	device_claim_backend_kind_t *out_kind);
const device_claim_profile_backend_t *device_claim_profile_backend_get(
	device_claim_backend_kind_t kind);

void device_claim_profile_com2_publication(
	device_discovery_publication_t *publication);
void device_claim_profile_bochs_vga_publication(uintptr_t physical_base,
	uint64_t length, device_discovery_publication_t *publication);
#ifdef ZERO_HOST_TEST
void device_claim_profile_ahci_test_publication(uintptr_t physical_base,
	device_discovery_publication_t *publication);
#endif
