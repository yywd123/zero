#include <string.h>

#include <service/device_v1.h>

#include "test.h"

static device_v1_identity_t identity(uint8_t value) {
	device_v1_identity_t result = {0};
	result.bytes[0] = value;
	result.bytes[15] = (uint8_t)(value ^ 0xa5);
	return result;
}

static device_v1_snapshot_t snapshot(void) {
	device_v1_snapshot_t result = {0};
	result.epoch = 7;
	result.device_count = 4;
	for(uint16_t i = 0; i < result.device_count; i++) {
		result.devices[i].identity = identity((uint8_t)(i + 1));
		result.devices[i].generation = 10 + i;
	}
	result.devices[0].resource_count = 2;
	result.devices[0].resources[0] = (device_v1_resource_descriptor_t) {
		.identity = 100, .base = 0x3f8, .length = 8,
		.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
			| DEVICE_V1_RESOURCE_RIGHT_READ | DEVICE_V1_RESOURCE_RIGHT_WRITE,
		.type = DEVICE_V1_RESOURCE_PIO,
	};
	result.devices[0].resources[1] = (device_v1_resource_descriptor_t) {
		.identity = 101, .base = 4, .length = 1,
		.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
			| DEVICE_V1_RESOURCE_RIGHT_BIND,
		.type = DEVICE_V1_RESOURCE_IRQ,
	};
	result.devices[1].resource_count = 1;
	result.devices[1].resources[0] = (device_v1_resource_descriptor_t) {
		.identity = 200, .base = 0xf0000000, .length = 0x2000,
		.rights = DEVICE_V1_RESOURCE_RIGHT_INSPECT
			| DEVICE_V1_RESOURCE_RIGHT_READ | DEVICE_V1_RESOURCE_RIGHT_WRITE,
		.type = DEVICE_V1_RESOURCE_MMIO,
	};
	result.dependencies[0] = (device_v1_dependency_t) {
		.first = identity(1), .second = identity(2),
		.reasons = DEVICE_V1_DEPENDENCY_ISOLATION,
	};
	result.dependencies[1] = (device_v1_dependency_t) {
		.first = identity(2), .second = identity(3),
		.reasons = DEVICE_V1_DEPENDENCY_RESET,
	};
	result.dependencies[2] = (device_v1_dependency_t) {
		.first = identity(3), .second = identity(4),
		.reasons = DEVICE_V1_DEPENDENCY_SHARED_RESOURCE,
	};
	result.dependency_count = 3;
	return result;
}

static bool snapshot_validation_test(void) {
	device_v1_core_t core;
	device_v1_core_init(&core, 0x1234, 50);
	device_v1_snapshot_t value = snapshot();
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_OK);
	device_v1_snapshot_t exported;
	TEST_CHECK(device_v1_snapshot_export(&core, &exported) == DEVICE_V1_OK
		&& exported.epoch == 7 && exported.device_count == 4);
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_STALE);
	value.epoch++;
	value.devices[1].identity = value.devices[0].identity;
	TEST_CHECK(device_v1_snapshot_replace(&core, &value)
		== DEVICE_V1_ALREADY_EXISTS);
	value = snapshot();
	value.epoch++;
	value.devices[0].resources[0].length = 0;
	TEST_CHECK(device_v1_snapshot_replace(&core, &value)
		== DEVICE_V1_INVALID_ARGUMENT);
	value = snapshot();
	value.epoch++;
	value.devices[0].generation--;
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_STALE);
	return true;
}

static bool proposal_accept_test(void) {
	device_v1_core_t core;
	device_v1_core_init(&core, 0x987654321ULL, 100);
	device_v1_snapshot_t value = snapshot();
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_OK);
	device_v1_claim_proposal_t proposal;
	TEST_CHECK(device_v1_claim_propose(&core, &value.devices[0].identity, 11, 77,
		1000, 2000, &proposal) == DEVICE_V1_OK);
	TEST_CHECK(proposal.snapshot_epoch == 7 && proposal.owner_identity == 77
		&& (proposal.token_low != 0 || proposal.token_high != 0)
		&& proposal.member_count == 4);
	TEST_CHECK(proposal.members[0].generation == 10
		&& (proposal.members[1].reasons & DEVICE_V1_DEPENDENCY_ISOLATION)
		&& (proposal.members[2].reasons & DEVICE_V1_DEPENDENCY_RESET)
		&& (proposal.members[3].reasons
			& DEVICE_V1_DEPENDENCY_SHARED_RESOURCE));
	device_v1_claim_proposal_t tampered = proposal;
	tampered.member_count--;
	device_v1_claim_t claim;
	TEST_CHECK(device_v1_claim_accept(&core, &tampered, 11, 1500, &claim)
		== DEVICE_V1_TAMPERED);
	tampered = proposal;
	tampered.members[1].generation++;
	TEST_CHECK(device_v1_claim_accept(&core, &tampered, 11, 1500, &claim)
		== DEVICE_V1_TAMPERED);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 12, 1500, &claim)
		== DEVICE_V1_TAMPERED);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 11, 1500, &claim)
		== DEVICE_V1_OK);
	TEST_CHECK(claim.identity == 1 && claim.member_count == 4
		&& claim.owner_identity == 77);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 11, 1500, &claim)
		== DEVICE_V1_STALE);
	device_v1_claim_proposal_t conflicting;
	TEST_CHECK(device_v1_claim_propose(&core, &value.devices[3].identity, 11, 88,
		1500, 2500, &conflicting) == DEVICE_V1_ALREADY_CLAIMED);
	return true;
}

static bool expiry_and_epoch_test(void) {
	device_v1_core_t core;
	device_v1_core_init(&core, 1, 1);
	device_v1_snapshot_t value = snapshot();
	device_v1_identity_t requested = identity(1);
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_OK);
	device_v1_claim_proposal_t proposal;
	device_v1_claim_t claim;
	TEST_CHECK(device_v1_claim_propose(&core, &requested, 1, 9, 10, 20,
		&proposal) == DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 1, 20, &claim)
		== DEVICE_V1_EXPIRED);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 1, 19, &claim)
		== DEVICE_V1_STALE);
	TEST_CHECK(device_v1_claim_propose(&core, &requested, 1, 9, 20, 30,
		&proposal) == DEVICE_V1_OK);
	value.epoch = 8;
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 1, 21, &claim)
		== DEVICE_V1_STALE);
	for(uint16_t i = 0; i < DEVICE_V1_MAX_PROPOSALS; i++)
		TEST_CHECK(device_v1_claim_propose(&core, &requested, 1, 9, 30,
			31 + i, &proposal) == DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_propose(&core, &requested, 1, 9, 30, 100,
		&proposal) == DEVICE_V1_RESOURCE_EXHAUSTED);
	TEST_CHECK(device_v1_claim_propose(&core, &requested, 1, 9, 40, 100,
		&proposal) == DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_cancel(&core, &proposal, 2)
		== DEVICE_V1_TAMPERED);
	TEST_CHECK(device_v1_claim_cancel(&core, &proposal, 1) == DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 1, 41, &claim)
		== DEVICE_V1_STALE);
	return true;
}

static bool derivation_and_revoke_test(void) {
	device_v1_core_t core;
	device_v1_core_init(&core, 2, 20);
	device_v1_snapshot_t value = snapshot();
	device_v1_identity_t requested = identity(1);
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_OK);
	device_v1_claim_proposal_t proposal;
	device_v1_claim_t claim;
	TEST_CHECK(device_v1_claim_propose(&core, &requested, 2, 44, 1, 100,
		&proposal) == DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 2, 2, &claim)
		== DEVICE_V1_OK);
	device_v1_resource_authority_t authority;
	TEST_CHECK(device_v1_resource_derive(&core, claim.identity, 44, &requested,
		100, 2, 4, DEVICE_V1_RESOURCE_RIGHT_READ, &authority) == DEVICE_V1_OK);
	TEST_CHECK(authority.resource.base == 0x3fa && authority.resource.length == 4
		&& authority.resource.rights == DEVICE_V1_RESOURCE_RIGHT_READ
		&& authority.device_generation == 10);
	TEST_CHECK(device_v1_resource_derive(&core, claim.identity, 44, &requested,
		100, 0, 8, DEVICE_V1_RESOURCE_RIGHT_RESET, &authority)
		== DEVICE_V1_RIGHTS_EXPANSION);
	TEST_CHECK(device_v1_resource_derive(&core, claim.identity, 44, &requested,
		100, 7, 2, DEVICE_V1_RESOURCE_RIGHT_READ, &authority)
		== DEVICE_V1_RANGE_EXPANSION);
	TEST_CHECK(device_v1_resource_derive(&core, claim.identity, 45, &requested,
		100, 0, 1, DEVICE_V1_RESOURCE_RIGHT_READ, &authority)
		== DEVICE_V1_NOT_OWNER);
	device_v1_cleanup_plan_t plan;
	TEST_CHECK(device_v1_claim_revoke_prepare(&core, claim.identity, 45, &plan)
		== DEVICE_V1_NOT_OWNER);
	TEST_CHECK(device_v1_claim_revoke_prepare(&core, claim.identity, 44, &plan)
		== DEVICE_V1_OK);
	TEST_CHECK(plan.claim_identity == claim.identity && plan.member_count == 4
		&& plan.entry_count == 3);
	TEST_CHECK(plan.entries[0].previous_generation == 10
		&& plan.entries[0].next_generation == 11
		&& (plan.entries[0].actions & DEVICE_V1_CLEANUP_DISABLE_ACCESS));
	TEST_CHECK(plan.entries[1].resource_type == DEVICE_V1_RESOURCE_IRQ
		&& (plan.entries[1].actions & DEVICE_V1_CLEANUP_MASK_IRQ));
	TEST_CHECK(plan.entries[2].resource_type == DEVICE_V1_RESOURCE_MMIO
		&& (plan.entries[2].actions & DEVICE_V1_CLEANUP_UNMAP));
	device_v1_snapshot_t exported;
	TEST_CHECK(device_v1_snapshot_export(&core, &exported) == DEVICE_V1_OK
		&& exported.epoch == 7 && exported.devices[0].generation == 10);
	TEST_CHECK(device_v1_resource_derive(&core, claim.identity, 44, &requested,
		100, 0, 1, DEVICE_V1_RESOURCE_RIGHT_READ, &authority)
		== DEVICE_V1_REVOKING);
	device_v1_claim_proposal_t blocked;
	TEST_CHECK(device_v1_claim_propose(&core, &requested, 2, 99, 2, 100,
		&blocked) == DEVICE_V1_ALREADY_CLAIMED);
	TEST_CHECK(device_v1_claim_revoke_abort(&core, claim.identity, 44)
		== DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_revoke_prepare(&core, claim.identity, 44, &plan)
		== DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_revoke_commit(&core, claim.identity, 44)
		== DEVICE_V1_OK);
	TEST_CHECK(device_v1_resource_derive(&core, claim.identity, 44, &requested,
		100, 0, 1, DEVICE_V1_RESOURCE_RIGHT_READ, &authority)
		== DEVICE_V1_NOT_FOUND);
	TEST_CHECK(device_v1_snapshot_export(&core, &exported) == DEVICE_V1_OK
		&& exported.epoch == 8 && exported.devices[0].generation == 11
		&& exported.devices[3].generation == 14);
	return true;
}

static bool driver_death_test(void) {
	device_v1_core_t core;
	device_v1_core_init(&core, 3, 30);
	device_v1_snapshot_t value = snapshot();
	value.dependency_count = 0;
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_OK);
	device_v1_claim_proposal_t proposal;
	device_v1_claim_t claim;
	for(uint8_t device = 1; device <= 2; device++) {
		device_v1_identity_t id = identity(device);
		TEST_CHECK(device_v1_claim_propose(&core, &id, 3, 55, 1, 100, &proposal)
			== DEVICE_V1_OK);
		TEST_CHECK(device_v1_claim_accept(&core, &proposal, 3, 2, &claim)
			== DEVICE_V1_OK);
	}
	uint16_t count = 0;
	device_v1_cleanup_plan_t plans[2];
	TEST_CHECK(device_v1_driver_dead_prepare(&core, 55, plans, 1, &count)
		== DEVICE_V1_RESOURCE_EXHAUSTED && count == 2);
	TEST_CHECK(device_v1_driver_dead_prepare(&core, 55, plans, 2, &count)
		== DEVICE_V1_OK && count == 2);
	TEST_CHECK(plans[0].previous_owner_identity == 55
		&& plans[1].previous_owner_identity == 55);
	TEST_CHECK(device_v1_claim_revoke_commit(&core, plans[0].claim_identity, 55)
		== DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_revoke_commit(&core, plans[1].claim_identity, 55)
		== DEVICE_V1_OK);
	TEST_CHECK(device_v1_driver_dead_prepare(&core, 55, plans, 2, &count)
		== DEVICE_V1_OK && count == 0);
	return true;
}

static bool active_claim_snapshot_test(void) {
	device_v1_core_t core;
	device_v1_core_init(&core, 4, 40);
	device_v1_snapshot_t value = snapshot();
	value.dependency_count = 0;
	device_v1_identity_t requested = identity(1);
	TEST_CHECK(device_v1_snapshot_replace(&core, &value) == DEVICE_V1_OK);
	device_v1_claim_proposal_t proposal;
	device_v1_claim_t claim;
	TEST_CHECK(device_v1_claim_propose(&core, &requested, 4, 66, 1, 100,
		&proposal) == DEVICE_V1_OK);
	TEST_CHECK(device_v1_claim_accept(&core, &proposal, 4, 2, &claim)
		== DEVICE_V1_OK);
	device_v1_snapshot_t replacement = value;
	replacement.epoch++;
	replacement.devices[0].resources[0].base++;
	TEST_CHECK(device_v1_snapshot_replace(&core, &replacement)
		== DEVICE_V1_ALREADY_CLAIMED);
	replacement = value;
	replacement.epoch++;
	replacement.devices[0].generation++;
	TEST_CHECK(device_v1_snapshot_replace(&core, &replacement)
		== DEVICE_V1_ALREADY_CLAIMED);
	replacement = value;
	replacement.epoch++;
	replacement.devices[2].flags = 9;
	TEST_CHECK(device_v1_snapshot_replace(&core, &replacement) == DEVICE_V1_OK);
	replacement.epoch++;
	replacement.dependencies[0] = (device_v1_dependency_t) {
		.first = identity(1), .second = identity(2),
		.reasons = DEVICE_V1_DEPENDENCY_RESET,
	};
	replacement.dependency_count = 1;
	TEST_CHECK(device_v1_snapshot_replace(&core, &replacement)
		== DEVICE_V1_ALREADY_CLAIMED);
	return true;
}

bool device_v1_test(void) {
	return snapshot_validation_test() && proposal_accept_test()
		&& expiry_and_epoch_test() && derivation_and_revoke_test()
		&& driver_death_test() && active_claim_snapshot_test();
}

#ifdef DEVICE_V1_STANDALONE_TEST
int main(void) {
	return device_v1_test() ? 0 : 1;
}
#endif
