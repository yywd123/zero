#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <service/experimental/registry_api.h>
#include <service/experimental/registry_protocol.h>

#define ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH 1U
#define ZERO_EXPERIMENTAL_CONTRACT_PACKAGE_DIGEST_SIZE 32U

/* Internal composition identity; this is not a serialized public wire record. */
typedef struct zero_experimental_contract_identity {
	uint32_t api_epoch;
	uint32_t registry_api_epoch;
	uint32_t registry_protocol_epoch;
	uint32_t supervisor_incarnation;
	uint64_t issuer_identity;
	uint64_t target_process_identity;
	uint8_t package_digest[ZERO_EXPERIMENTAL_CONTRACT_PACKAGE_DIGEST_SIZE];
} zero_experimental_contract_identity_t;

static inline bool zero_contract_identity_immutable_equal(
		const zero_experimental_contract_identity_t *left,
		const zero_experimental_contract_identity_t *right) {
	if(!left || !right || left->api_epoch != right->api_epoch
			|| left->registry_api_epoch != right->registry_api_epoch
			|| left->registry_protocol_epoch != right->registry_protocol_epoch
			|| left->issuer_identity != right->issuer_identity) return false;
	for(uint32_t i = 0; i < ZERO_EXPERIMENTAL_CONTRACT_PACKAGE_DIGEST_SIZE; i++)
		if(left->package_digest[i] != right->package_digest[i]) return false;
	return true;
}

static inline bool zero_contract_identity_valid(
		const zero_experimental_contract_identity_t *identity) {
	if(!identity || identity->api_epoch == 0
		|| identity->registry_api_epoch == 0
		|| identity->registry_protocol_epoch == 0
		|| identity->issuer_identity == 0
		|| identity->supervisor_incarnation == 0) return false;
	for(uint32_t i = 0; i < ZERO_EXPERIMENTAL_CONTRACT_PACKAGE_DIGEST_SIZE; i++)
		if(identity->package_digest[i] != 0) return true;
	return false;
}
