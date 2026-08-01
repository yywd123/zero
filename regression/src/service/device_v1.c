#include <service/device_v1.h>

static void zero_bytes(void *buffer, size_t size) {
	uint8_t *bytes = buffer;
	for(size_t i = 0; i < size; i++) bytes[i] = 0;
}

static void copy_bytes(void *destination, const void *source, size_t size) {
	uint8_t *out = destination;
	const uint8_t *in = source;
	for(size_t i = 0; i < size; i++) out[i] = in[i];
}

static bool equal_bytes(const void *first, const void *second, size_t size) {
	const uint8_t *a = first;
	const uint8_t *b = second;
	uint8_t difference = 0;
	for(size_t i = 0; i < size; i++) difference |= a[i] ^ b[i];
	return difference == 0;
}

static bool identity_valid(const device_v1_identity_t *identity) {
	uint8_t value = 0;
	for(size_t i = 0; i < sizeof(identity->bytes); i++) value |= identity->bytes[i];
	return value != 0;
}

static bool identity_equal(const device_v1_identity_t *first,
		const device_v1_identity_t *second) {
	return equal_bytes(first, second, sizeof(*first));
}

static int device_index(const device_v1_snapshot_t *snapshot,
		const device_v1_identity_t *identity) {
	for(uint16_t i = 0; i < snapshot->device_count; i++)
		if(identity_equal(&snapshot->devices[i].identity, identity)) return (int)i;
	return -1;
}

static bool group_compute(const device_v1_snapshot_t *snapshot, int requested,
		bool included[DEVICE_V1_MAX_DEVICES],
		uint32_t reasons[DEVICE_V1_MAX_DEVICES]) {
	if(!snapshot || requested < 0 || requested >= snapshot->device_count
			|| snapshot->device_count > DEVICE_V1_MAX_DEVICES
			|| snapshot->dependency_count > DEVICE_V1_MAX_DEPENDENCIES)
		return false;
	included[requested] = true;
	bool changed = true;
	while(changed) {
		changed = false;
		for(uint16_t d = 0; d < snapshot->dependency_count; d++) {
			const device_v1_dependency_t *dependency = &snapshot->dependencies[d];
			int first = device_index(snapshot, &dependency->first);
			int second = device_index(snapshot, &dependency->second);
			if(first < 0 || second < 0 || first >= snapshot->device_count
					|| second >= snapshot->device_count)
				return false;
			if(included[first] && !included[second]) {
				included[second] = true;
				reasons[second] |= dependency->reasons;
				changed = true;
			}
			if(included[second] && !included[first]) {
				included[first] = true;
				reasons[first] |= dependency->reasons;
				changed = true;
			}
			if(included[first] && included[second]) {
				reasons[first] |= dependency->reasons;
				reasons[second] |= dependency->reasons;
			}
		}
	}
	return true;
}

static uint64_t rotate_left(uint64_t value, uint32_t bits) {
	return (value << bits) | (value >> (64 - bits));
}

static uint64_t token_word(const device_v1_core_t *core, uint64_t counter,
		uint64_t domain) {
	uint64_t v0 = UINT64_C(0x736f6d6570736575) ^ core->token_key[0];
	uint64_t v1 = UINT64_C(0x646f72616e646f6d) ^ core->token_key[1];
	uint64_t v2 = UINT64_C(0x6c7967656e657261) ^ core->token_key[0];
	uint64_t v3 = UINT64_C(0x7465646279746573) ^ core->token_key[1];
	uint64_t message = counter ^ domain;
#define TOKEN_ROUND() do { \
	v0 += v1; v1 = rotate_left(v1, 13); v1 ^= v0; v0 = rotate_left(v0, 32); \
	v2 += v3; v3 = rotate_left(v3, 16); v3 ^= v2; \
	v0 += v3; v3 = rotate_left(v3, 21); v3 ^= v0; \
	v2 += v1; v1 = rotate_left(v1, 17); v1 ^= v2; v2 = rotate_left(v2, 32); \
} while(0)
	v3 ^= message;
	TOKEN_ROUND();
	TOKEN_ROUND();
	v0 ^= message;
	v2 ^= UINT64_C(0xff);
	TOKEN_ROUND();
	TOKEN_ROUND();
	TOKEN_ROUND();
	TOKEN_ROUND();
#undef TOKEN_ROUND
	return v0 ^ v1 ^ v2 ^ v3;
}

static bool resource_valid(const device_v1_resource_descriptor_t *resource) {
	if(resource->identity == 0 || resource->type < DEVICE_V1_RESOURCE_PIO
			|| resource->type > DEVICE_V1_RESOURCE_POWER || resource->length == 0
			|| resource->rights == 0
			|| (resource->rights & ~DEVICE_V1_RESOURCE_RIGHT_MASK) != 0)
		return false;
	if(resource->base > UINT64_MAX - (resource->length - 1)) return false;
	return true;
}

static device_v1_status_t snapshot_validate(const device_v1_snapshot_t *snapshot) {
	if(!snapshot || snapshot->epoch == 0 || snapshot->device_count == 0
			|| snapshot->device_count > DEVICE_V1_MAX_DEVICES
			|| snapshot->dependency_count > DEVICE_V1_MAX_DEPENDENCIES
			|| snapshot->reserved != 0) return DEVICE_V1_INVALID_ARGUMENT;
	for(uint16_t i = 0; i < snapshot->device_count; i++) {
		const device_v1_snapshot_device_t *device = &snapshot->devices[i];
		if(!identity_valid(&device->identity) || device->generation == 0
				|| device->resource_count > DEVICE_V1_MAX_RESOURCES
				|| device->reserved != 0) return DEVICE_V1_INVALID_ARGUMENT;
		for(uint16_t previous = 0; previous < i; previous++)
			if(identity_equal(&device->identity,
					&snapshot->devices[previous].identity))
				return DEVICE_V1_ALREADY_EXISTS;
		for(uint16_t r = 0; r < device->resource_count; r++) {
			if(!resource_valid(&device->resources[r]))
				return DEVICE_V1_INVALID_ARGUMENT;
			for(uint16_t previous = 0; previous < r; previous++)
				if(device->resources[previous].identity
						== device->resources[r].identity)
					return DEVICE_V1_ALREADY_EXISTS;
		}
	}
	for(uint16_t i = 0; i < snapshot->dependency_count; i++) {
		const device_v1_dependency_t *dependency = &snapshot->dependencies[i];
		if(dependency->reserved != 0 || dependency->reasons == 0
				|| (dependency->reasons & ~DEVICE_V1_DEPENDENCY_MASK) != 0
				|| identity_equal(&dependency->first, &dependency->second)
				|| device_index(snapshot, &dependency->first) < 0
				|| device_index(snapshot, &dependency->second) < 0)
			return DEVICE_V1_INVALID_ARGUMENT;
	}
	return DEVICE_V1_OK;
}

void device_v1_core_init(device_v1_core_t *core, uint64_t token_key_low,
		uint64_t token_key_high) {
	if(!core) return;
	zero_bytes(core, sizeof(*core));
	core->token_key[0] = token_key_low ? token_key_low : 1;
	core->token_key[1] = token_key_high ? token_key_high : 1;
	core->next_token = 1;
	core->next_claim_identity = 1;
}

device_v1_status_t device_v1_snapshot_replace(device_v1_core_t *core,
		const device_v1_snapshot_t *snapshot) {
	if(!core) return DEVICE_V1_INVALID_ARGUMENT;
	device_v1_status_t status = snapshot_validate(snapshot);
	if(status != DEVICE_V1_OK) return status;
	if(core->snapshot.epoch && snapshot->epoch <= core->snapshot.epoch)
		return DEVICE_V1_STALE;
	for(uint16_t i = 0; i < core->snapshot.device_count; i++) {
		int next = device_index(snapshot, &core->snapshot.devices[i].identity);
		if(next >= 0 && snapshot->devices[next].generation
				< core->snapshot.devices[i].generation) return DEVICE_V1_STALE;
	}
	for(uint16_t c = 0; c < DEVICE_V1_MAX_CLAIMS; c++) {
		if(!core->claims[c].occupied) continue;
		const device_v1_claim_t *claim = &core->claims[c].claim;
		int root = device_index(snapshot, &claim->members[0].identity);
		if(root < 0) return DEVICE_V1_ALREADY_CLAIMED;
		bool included[DEVICE_V1_MAX_DEVICES] = {false};
		uint32_t reasons[DEVICE_V1_MAX_DEVICES] = {0};
		if(claim->member_count == 0
				|| claim->member_count > DEVICE_V1_MAX_DEVICES
				|| !group_compute(snapshot, root, included, reasons))
			return DEVICE_V1_ALREADY_CLAIMED;
		uint16_t member_count = 0;
		for(uint16_t i = 0; i < snapshot->device_count; i++) {
			if(!included[i]) continue;
			if(member_count >= claim->member_count
					|| !identity_equal(&snapshot->devices[i].identity,
						&claim->members[member_count].identity)
					|| snapshot->devices[i].generation
						!= claim->members[member_count].generation
					|| reasons[i] != claim->members[member_count].reasons)
				return DEVICE_V1_ALREADY_CLAIMED;
			member_count++;
		}
		if(member_count != claim->member_count)
			return DEVICE_V1_ALREADY_CLAIMED;
		for(uint16_t m = 0; m < core->claims[c].claim.member_count; m++) {
			const device_v1_group_member_t *member =
				&core->claims[c].claim.members[m];
			int next = device_index(snapshot, &member->identity);
			if(next < 0 || snapshot->devices[next].generation != member->generation)
				return DEVICE_V1_ALREADY_CLAIMED;
			int current = device_index(&core->snapshot, &member->identity);
			if(current < 0 || !equal_bytes(&snapshot->devices[next],
					&core->snapshot.devices[current],
					sizeof(snapshot->devices[next])))
				return DEVICE_V1_ALREADY_CLAIMED;
		}
	}
	copy_bytes(&core->snapshot, snapshot, sizeof(*snapshot));
	zero_bytes(core->proposals, sizeof(core->proposals));
	return DEVICE_V1_OK;
}

device_v1_status_t device_v1_snapshot_export(const device_v1_core_t *core,
		device_v1_snapshot_t *out_snapshot) {
	if(!core || !out_snapshot || core->snapshot.epoch == 0)
		return DEVICE_V1_INVALID_ARGUMENT;
	copy_bytes(out_snapshot, &core->snapshot, sizeof(*out_snapshot));
	return DEVICE_V1_OK;
}

static int proposal_slot(device_v1_core_t *core, uint64_t now_ns) {
	for(uint16_t i = 0; i < DEVICE_V1_MAX_PROPOSALS; i++) {
		if(core->proposals[i].occupied
				&& now_ns >= core->proposals[i].proposal.expiry_ns)
			zero_bytes(&core->proposals[i], sizeof(core->proposals[i]));
		if(!core->proposals[i].occupied) return (int)i;
	}
	return -1;
}

static bool device_claimed(const device_v1_core_t *core, int index) {
	for(uint16_t c = 0; c < DEVICE_V1_MAX_CLAIMS; c++) {
		if(!core->claims[c].occupied) continue;
		for(uint16_t m = 0; m < core->claims[c].claim.member_count; m++)
			if(identity_equal(&core->claims[c].claim.members[m].identity,
					&core->snapshot.devices[index].identity)) return true;
	}
	return false;
}

device_v1_status_t device_v1_claim_propose(device_v1_core_t *core,
		const device_v1_identity_t *requested_device, uint64_t manager_authority,
		uint64_t owner_identity, uint64_t now_ns, uint64_t expiry_ns,
		device_v1_claim_proposal_t *out_proposal) {
	if(!core || !requested_device || !manager_authority || !owner_identity
			|| !out_proposal
			|| expiry_ns <= now_ns || core->snapshot.epoch == 0)
		return DEVICE_V1_INVALID_ARGUMENT;
	int requested = device_index(&core->snapshot, requested_device);
	if(requested < 0) return DEVICE_V1_NOT_FOUND;
	int slot = proposal_slot(core, now_ns);
	if(slot < 0 || core->next_token == 0 || core->next_token == UINT64_MAX)
		return DEVICE_V1_RESOURCE_EXHAUSTED;
	bool included[DEVICE_V1_MAX_DEVICES] = {false};
	uint32_t reasons[DEVICE_V1_MAX_DEVICES] = {0};
	if(!group_compute(&core->snapshot, requested, included, reasons))
		return DEVICE_V1_INVALID_ARGUMENT;
	device_v1_claim_proposal_t proposal;
	zero_bytes(&proposal, sizeof(proposal));
	proposal.snapshot_epoch = core->snapshot.epoch;
	proposal.owner_identity = owner_identity;
	uint64_t counter = core->next_token++;
	proposal.token_low = token_word(core, counter, 0);
	proposal.token_high = token_word(core, counter, UINT64_C(0xa5a5a5a5a5a5a5a5));
	if(proposal.token_low == 0 && proposal.token_high == 0)
		proposal.token_high = 1;
	proposal.expiry_ns = expiry_ns;
	for(uint16_t i = 0; i < core->snapshot.device_count; i++) {
		if(!included[i]) continue;
		if(device_claimed(core, i)) return DEVICE_V1_ALREADY_CLAIMED;
		if(proposal.member_count >= DEVICE_V1_MAX_DEVICES)
			return DEVICE_V1_RESOURCE_EXHAUSTED;
		device_v1_group_member_t *member =
			&proposal.members[proposal.member_count++];
		member->identity = core->snapshot.devices[i].identity;
		member->generation = core->snapshot.devices[i].generation;
		member->reasons = reasons[i];
	}
	core->proposals[slot].proposal = proposal;
	core->proposals[slot].manager_authority = manager_authority;
	core->proposals[slot].occupied = true;
	*out_proposal = proposal;
	return DEVICE_V1_OK;
}

device_v1_status_t device_v1_claim_accept(device_v1_core_t *core,
		const device_v1_claim_proposal_t *proposal, uint64_t manager_authority,
		uint64_t now_ns, device_v1_claim_t *out_claim) {
	if(!core || !proposal || !manager_authority || !out_claim
			|| (proposal->token_low == 0 && proposal->token_high == 0)
			|| proposal->member_count == 0
			|| proposal->member_count > DEVICE_V1_MAX_DEVICES)
		return DEVICE_V1_INVALID_ARGUMENT;
	int proposal_index = -1;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_PROPOSALS; i++)
		if(core->proposals[i].occupied
				&& core->proposals[i].proposal.token_low == proposal->token_low
				&& core->proposals[i].proposal.token_high == proposal->token_high) {
			proposal_index = (int)i;
			break;
		}
	if(proposal_index < 0) return DEVICE_V1_STALE;
	device_v1_proposal_slot_t *slot = &core->proposals[proposal_index];
	if(slot->manager_authority != manager_authority
			|| !equal_bytes(proposal, &slot->proposal, sizeof(*proposal)))
		return DEVICE_V1_TAMPERED;
	if(now_ns >= proposal->expiry_ns) {
		slot->occupied = false;
		return DEVICE_V1_EXPIRED;
	}
	if(proposal->snapshot_epoch != core->snapshot.epoch) {
		slot->occupied = false;
		return DEVICE_V1_STALE;
	}
	int claim_slot = -1;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++)
		if(!core->claims[i].occupied) {
			claim_slot = (int)i;
			break;
		}
	if(claim_slot < 0 || core->next_claim_identity == 0
			|| core->next_claim_identity == UINT64_MAX)
		return DEVICE_V1_RESOURCE_EXHAUSTED;
	for(uint16_t m = 0; m < proposal->member_count; m++) {
		int index = device_index(&core->snapshot, &proposal->members[m].identity);
		if(index < 0 || core->snapshot.devices[index].generation
				!= proposal->members[m].generation) {
			slot->occupied = false;
			return DEVICE_V1_STALE;
		}
		if(device_claimed(core, index)) return DEVICE_V1_ALREADY_CLAIMED;
	}
	device_v1_claim_t claim;
	zero_bytes(&claim, sizeof(claim));
	claim.identity = core->next_claim_identity++;
	claim.owner_identity = proposal->owner_identity;
	claim.manager_authority = manager_authority;
	claim.snapshot_epoch = proposal->snapshot_epoch;
	claim.member_count = proposal->member_count;
	copy_bytes(claim.members, proposal->members,
		proposal->member_count * sizeof(proposal->members[0]));
	core->claims[claim_slot].claim = claim;
	core->claims[claim_slot].occupied = true;
	slot->occupied = false;
	*out_claim = claim;
	return DEVICE_V1_OK;
}

device_v1_status_t device_v1_claim_cancel(device_v1_core_t *core,
		const device_v1_claim_proposal_t *proposal, uint64_t manager_authority) {
	if(!core || !proposal || !manager_authority
			|| (proposal->token_low == 0 && proposal->token_high == 0))
		return DEVICE_V1_INVALID_ARGUMENT;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_PROPOSALS; i++) {
		device_v1_proposal_slot_t *slot = &core->proposals[i];
		if(!slot->occupied || slot->proposal.token_low != proposal->token_low
				|| slot->proposal.token_high != proposal->token_high) continue;
		if(slot->manager_authority != manager_authority
				|| !equal_bytes(proposal, &slot->proposal, sizeof(*proposal)))
			return DEVICE_V1_TAMPERED;
		zero_bytes(slot, sizeof(*slot));
		return DEVICE_V1_OK;
	}
	return DEVICE_V1_STALE;
}

static uint32_t cleanup_actions(uint32_t type) {
	uint32_t actions = DEVICE_V1_CLEANUP_REVOKE_AUTHORITY;
	if(type == DEVICE_V1_RESOURCE_MMIO) actions |= DEVICE_V1_CLEANUP_UNMAP;
	if(type == DEVICE_V1_RESOURCE_PIO || type == DEVICE_V1_RESOURCE_BUS_CONFIG
			|| type == DEVICE_V1_RESOURCE_POWER)
		actions |= DEVICE_V1_CLEANUP_DISABLE_ACCESS;
	if(type == DEVICE_V1_RESOURCE_IRQ) actions |= DEVICE_V1_CLEANUP_MASK_IRQ;
	if(type == DEVICE_V1_RESOURCE_RESET) actions |= DEVICE_V1_CLEANUP_RESET;
	return actions;
}

static device_v1_status_t revoke_preflight(const device_v1_core_t *core,
		const device_v1_claim_t *claim) {
	if(core->snapshot.epoch == UINT64_MAX)
		return DEVICE_V1_GENERATION_EXHAUSTED;
	for(uint16_t m = 0; m < claim->member_count; m++) {
		int index = device_index(&core->snapshot, &claim->members[m].identity);
		if(index < 0 || core->snapshot.devices[index].generation == UINT64_MAX)
			return DEVICE_V1_GENERATION_EXHAUSTED;
	}
	return DEVICE_V1_OK;
}

static device_v1_status_t revoke_prepare_slot(device_v1_core_t *core,
		uint16_t slot,
		device_v1_cleanup_plan_t *out_plan) {
	device_v1_claim_t *claim = &core->claims[slot].claim;
	device_v1_status_t status = revoke_preflight(core, claim);
	if(status != DEVICE_V1_OK) return status;
	zero_bytes(out_plan, sizeof(*out_plan));
	out_plan->claim_identity = claim->identity;
	out_plan->previous_owner_identity = claim->owner_identity;
	out_plan->member_count = claim->member_count;
	for(uint16_t m = 0; m < claim->member_count; m++) {
		int index = device_index(&core->snapshot, &claim->members[m].identity);
		device_v1_snapshot_device_t *device = &core->snapshot.devices[index];
		uint64_t previous = device->generation;
		for(uint16_t r = 0; r < device->resource_count; r++) {
			device_v1_cleanup_entry_t *entry =
				&out_plan->entries[out_plan->entry_count++];
			entry->device_identity = device->identity;
			entry->previous_generation = previous;
			entry->next_generation = previous + 1;
			entry->resource_identity = device->resources[r].identity;
			entry->resource_type = device->resources[r].type;
			entry->actions = cleanup_actions(device->resources[r].type);
		}
	}
	core->claims[slot].revoking = true;
	return DEVICE_V1_OK;
}

static device_v1_status_t revoke_find(device_v1_core_t *core,
		uint64_t claim_identity, uint64_t owner_identity, uint16_t *out_slot) {
	if(!core || !claim_identity || !owner_identity || !out_slot)
		return DEVICE_V1_INVALID_ARGUMENT;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++) {
		if(!core->claims[i].occupied
				|| core->claims[i].claim.identity != claim_identity) continue;
		if(core->claims[i].claim.owner_identity != owner_identity)
			return DEVICE_V1_NOT_OWNER;
		*out_slot = i;
		return DEVICE_V1_OK;
	}
	return DEVICE_V1_NOT_FOUND;
}

device_v1_status_t device_v1_claim_revoke_prepare(device_v1_core_t *core,
		uint64_t claim_identity, uint64_t owner_identity,
		device_v1_cleanup_plan_t *out_plan) {
	if(!out_plan)
		return DEVICE_V1_INVALID_ARGUMENT;
	uint16_t slot;
	device_v1_status_t status = revoke_find(core, claim_identity, owner_identity,
		&slot);
	return status == DEVICE_V1_OK
		? revoke_prepare_slot(core, slot, out_plan) : status;
}

device_v1_status_t device_v1_claim_revoke_commit(device_v1_core_t *core,
		uint64_t claim_identity, uint64_t owner_identity) {
	uint16_t slot;
	device_v1_status_t status = revoke_find(core, claim_identity, owner_identity,
		&slot);
	if(status != DEVICE_V1_OK) return status;
	device_v1_claim_slot_t *claim_slot = &core->claims[slot];
	if(!claim_slot->revoking) return DEVICE_V1_INVALID_ARGUMENT;
	status = revoke_preflight(core, &claim_slot->claim);
	if(status != DEVICE_V1_OK) return status;
	for(uint16_t m = 0; m < claim_slot->claim.member_count; m++) {
		int index = device_index(&core->snapshot,
			&claim_slot->claim.members[m].identity);
		core->snapshot.devices[index].generation++;
	}
	core->snapshot.epoch++;
	zero_bytes(core->proposals, sizeof(core->proposals));
	zero_bytes(claim_slot, sizeof(*claim_slot));
	return DEVICE_V1_OK;
}

device_v1_status_t device_v1_claim_revoke_abort(device_v1_core_t *core,
		uint64_t claim_identity, uint64_t owner_identity) {
	uint16_t slot;
	device_v1_status_t status = revoke_find(core, claim_identity, owner_identity,
		&slot);
	if(status != DEVICE_V1_OK) return status;
	if(!core->claims[slot].revoking) return DEVICE_V1_INVALID_ARGUMENT;
	core->claims[slot].revoking = false;
	return DEVICE_V1_OK;
}

device_v1_status_t device_v1_driver_dead_prepare(device_v1_core_t *core,
		uint64_t owner_identity, device_v1_cleanup_plan_t *out_plans,
		uint16_t plan_capacity, uint16_t *out_plan_count) {
	if(!core || !owner_identity || !out_plans || !out_plan_count)
		return DEVICE_V1_INVALID_ARGUMENT;
	uint16_t required = 0;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++)
		if(core->claims[i].occupied
				&& core->claims[i].claim.owner_identity == owner_identity) required++;
	*out_plan_count = required;
	if(required > plan_capacity) return DEVICE_V1_RESOURCE_EXHAUSTED;
	if(required && core->snapshot.epoch > UINT64_MAX - required)
		return DEVICE_V1_GENERATION_EXHAUSTED;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++) {
		if(!core->claims[i].occupied
				|| core->claims[i].claim.owner_identity != owner_identity) continue;
		device_v1_status_t status = revoke_preflight(core, &core->claims[i].claim);
		if(status != DEVICE_V1_OK) return status;
	}
	uint16_t written = 0;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++) {
		if(!core->claims[i].occupied
				|| core->claims[i].claim.owner_identity != owner_identity) continue;
		device_v1_status_t status = revoke_prepare_slot(core, i,
			&out_plans[written]);
		if(status != DEVICE_V1_OK) return status;
		written++;
	}
	return DEVICE_V1_OK;
}

device_v1_status_t device_v1_manager_dead_prepare(device_v1_core_t *core,
		uint64_t manager_authority, device_v1_cleanup_plan_t *out_plans,
		uint16_t plan_capacity, uint16_t *out_plan_count) {
	if(!core || !manager_authority || !out_plans || !out_plan_count)
		return DEVICE_V1_INVALID_ARGUMENT;
	uint16_t required = 0;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++)
		if(core->claims[i].occupied
				&& core->claims[i].claim.manager_authority == manager_authority)
			required++;
	*out_plan_count = required;
	if(required > plan_capacity) return DEVICE_V1_RESOURCE_EXHAUSTED;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++) {
		if(!core->claims[i].occupied
				|| core->claims[i].claim.manager_authority != manager_authority)
			continue;
		device_v1_status_t status = revoke_preflight(core, &core->claims[i].claim);
		if(status != DEVICE_V1_OK) return status;
	}
	uint16_t written = 0;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++) {
		if(!core->claims[i].occupied
				|| core->claims[i].claim.manager_authority != manager_authority)
			continue;
		device_v1_status_t status = revoke_prepare_slot(core, i,
			&out_plans[written++]);
		if(status != DEVICE_V1_OK) return status;
	}
	return DEVICE_V1_OK;
}

device_v1_status_t device_v1_resource_derive(const device_v1_core_t *core,
		uint64_t claim_identity, uint64_t owner_identity,
		const device_v1_identity_t *device_identity, uint64_t resource_identity,
		uint64_t offset, uint64_t length, uint64_t rights,
		device_v1_resource_authority_t *out_authority) {
	if(!core || !claim_identity || !owner_identity || !device_identity
			|| !resource_identity || !length || !rights || !out_authority)
		return DEVICE_V1_INVALID_ARGUMENT;
	const device_v1_claim_t *claim = NULL;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++)
		if(core->claims[i].occupied
				&& core->claims[i].claim.identity == claim_identity) {
			claim = &core->claims[i].claim;
			break;
		}
	if(!claim) return DEVICE_V1_NOT_FOUND;
	if(claim->owner_identity != owner_identity) return DEVICE_V1_NOT_OWNER;
	for(uint16_t i = 0; i < DEVICE_V1_MAX_CLAIMS; i++)
		if(core->claims[i].occupied && &core->claims[i].claim == claim
				&& core->claims[i].revoking) return DEVICE_V1_REVOKING;
	const device_v1_group_member_t *member = NULL;
	for(uint16_t i = 0; i < claim->member_count; i++)
		if(identity_equal(&claim->members[i].identity, device_identity)) {
			member = &claim->members[i];
			break;
		}
	if(!member) return DEVICE_V1_NOT_OWNER;
	int index = device_index(&core->snapshot, device_identity);
	if(index < 0 || core->snapshot.devices[index].generation != member->generation)
		return DEVICE_V1_STALE;
	const device_v1_resource_descriptor_t *resource = NULL;
	for(uint16_t i = 0; i < core->snapshot.devices[index].resource_count; i++)
		if(core->snapshot.devices[index].resources[i].identity == resource_identity) {
			resource = &core->snapshot.devices[index].resources[i];
			break;
		}
	if(!resource) return DEVICE_V1_NOT_FOUND;
	if((rights & ~resource->rights) != 0) return DEVICE_V1_RIGHTS_EXPANSION;
	if(offset >= resource->length || length > resource->length - offset)
		return DEVICE_V1_RANGE_EXPANSION;
	zero_bytes(out_authority, sizeof(*out_authority));
	out_authority->claim_identity = claim_identity;
	out_authority->owner_identity = owner_identity;
	out_authority->device_identity = *device_identity;
	out_authority->device_generation = member->generation;
	out_authority->resource = *resource;
	out_authority->resource.base += offset;
	out_authority->resource.length = length;
	out_authority->resource.rights = rights;
	return DEVICE_V1_OK;
}
