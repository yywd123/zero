#include <stdio.h>
#include <string.h>

#include <service/experimental/registry_actor.h>

typedef struct fake_syscalls {
	uint64_t numbers[128];
	uint64_t handles[128];
	uint32_t count;
	uint64_t failure_numbers[8];
	int64_t failure_results[8];
	uint32_t failure_count;
	uint32_t failure_index;
} fake_syscalls_t;

static fake_syscalls_t fake;

static void fail_next(uint64_t number, int64_t result) {
	uint32_t index = fake.failure_count++;
	fake.failure_numbers[index] = number;
	fake.failure_results[index] = result;
}

int64_t zero_syscall6(uint64_t number, uint64_t argument0,
		uint64_t argument1, uint64_t argument2, uint64_t argument3,
		uint64_t argument4, uint64_t argument5) {
	(void)argument1;
	(void)argument2;
	(void)argument3;
	(void)argument4;
	(void)argument5;
	uint32_t index = fake.count++;
	fake.numbers[index] = number;
	fake.handles[index] = argument0;
	if(fake.failure_index < fake.failure_count
			&& fake.failure_numbers[fake.failure_index] == number)
		return fake.failure_results[fake.failure_index++];
	return 0;
}

int64_t zero_cap_revoke(uint64_t handle) {
	return zero_syscall6(SYSCALL_CAP_REVOKE, handle, 0, 0, 0, 0, 0);
}

int64_t zero_cap_close(uint64_t handle) {
	return zero_syscall6(SYSCALL_CAP_CLOSE, handle, 0, 0, 0, 0, 0);
}

int64_t zero_memory_map(uint64_t memory, uintptr_t address,
		uint64_t protections) {
	return zero_syscall6(SYSCALL_MEMORY_MAP, memory, address, protections,
		0, 0, 0);
}

int64_t zero_memory_unmap(uint64_t memory) {
	return zero_syscall6(SYSCALL_MEMORY_UNMAP, memory, 0, 0, 0, 0, 0);
}

__attribute__((noreturn)) void process_exit(uint64_t status) {
	(void)status;
	__builtin_trap();
}

static int check(bool condition, const char *message) {
	if(condition) return 0;
	fprintf(stderr, "registry actor test: %s\n", message);
	return 1;
}

static zero_experimental_registry_actor_enrollment_t enrollment(uint64_t identity) {
	return (zero_experimental_registry_actor_enrollment_t) {
		.contract_identity = {
			.api_epoch = ZERO_EXPERIMENTAL_CONTRACT_API_EPOCH,
			.registry_api_epoch = ZERO_EXPERIMENTAL_REGISTRY_API_EPOCH,
			.registry_protocol_epoch = ZERO_EXPERIMENTAL_REGISTRY_PROTOCOL_EPOCH,
			.supervisor_incarnation = 1,
			.issuer_identity = 2,
			.package_digest = {1},
		},
		.identity = identity,
		.process_install_capability = 10,
		.request_receive_endpoint = 11,
		.reply_send_endpoint = 12,
		.descriptor_slice = 13,
		.descriptor_memory = 14,
		.descriptor_token = 15,
		.descriptor_scratch_address = ZERO_PAGE_SIZE,
		.descriptor_size = ZERO_PAGE_SIZE,
		.provider = true,
	};
}

static int invalid_contract_rejected_test(void) {
	zero_experimental_registry_actor_t actor;
	zero_experimental_registry_actor_init(&actor, 1, 2);
	zero_experimental_registry_actor_enrollment_t item = enrollment(19);
	item.contract_identity.registry_protocol_epoch = 0;
	return check(zero_experimental_registry_actor_enroll(&actor, &item)
		== REGISTRY_INVALID_ARGUMENT, "actor rejects invalid contract identity");
}

static int publication_contract_mismatch_test(void) {
	zero_experimental_registry_actor_t actor;
	zero_experimental_registry_actor_init(&actor, 1, 2);
	zero_experimental_registry_actor_enrollment_t item = enrollment(21);
	if(check(zero_experimental_registry_actor_enroll(&actor, &item) == REGISTRY_OK,
			"enroll for publication contract test")) return 1;
	registry_key_t key = { .name_length = 3, .interface_id = {1}, .name = "svc" };
	registry_publish_tx_t transaction;
	if(check(registry_publish_prepare(&actor.core, item.identity, &key, 1, 0,
			1, 0, &transaction) == REGISTRY_OK,
			"publication prepares with enrollment contract")) return 1;
	actor.core.enrollments[0].contract_identity.package_digest[0] ^= 3;
	if(check(registry_publish_commit(&actor.core, &transaction, 30, 31, NULL)
			== REGISTRY_STALE_GENERATION,
			"publication contract mismatch fails closed")) return 1;
	if(check(actor.core.publications[0].state == REGISTRY_PUBLICATION_FREE,
			"mismatched publication is aborted")) return 1;
	if(check(registry_publish_prepare(&actor.core, item.identity, &key, 1, 0,
			1, 0, &transaction) == REGISTRY_OK,
			"publication can be retried after mismatch")) return 1;
	actor.core.publications[transaction.slot].contract_identity.package_digest[0] ^= 3;
	return check(registry_publish_commit(&actor.core, &transaction, 32, 33, NULL)
		== REGISTRY_STALE_GENERATION,
		"publication state mismatch fails closed");
}

static int source_fault_test(void) {
	zero_experimental_registry_actor_t actor;
	zero_experimental_registry_actor_init(&actor, 1, 2);
	zero_experimental_registry_actor_enrollment_t item = enrollment(20);
	if(check(zero_experimental_registry_actor_enroll(&actor, &item) == REGISTRY_OK,
			"enroll for cleanup fault test")) return 1;
	fail_next(SYSCALL_CAP_REVOKE, -SYSCALL_EBUSY);
	fail_next(SYSCALL_CAP_CLOSE, -SYSCALL_EIO);
	if(check(zero_experimental_registry_actor_unenroll(&actor, item.identity)
			== REGISTRY_OK, "core removal survives cleanup faults")) return 1;
	if(check(actor.cleanup_debts[0].handle == 11
			&& actor.cleanup_debts[0].stage == 1
			&& actor.cleanup_debts[1].handle == 12
			&& actor.cleanup_debts[1].stage == 2,
			"source revoke and close phases are recorded")) return 1;
	uint32_t retry_start = fake.count;
	if(check(zero_experimental_registry_actor_maintenance(&actor) == 0,
			"maintenance retries cleanup debt")) return 1;
	bool revoked_11 = false;
	bool revoked_12 = false;
	bool closed_12 = false;
	for(uint32_t i = retry_start; i < fake.count; i++) {
		if(fake.numbers[i] == SYSCALL_CAP_REVOKE && fake.handles[i] == 11)
			revoked_11 = true;
		if(fake.numbers[i] == SYSCALL_CAP_REVOKE && fake.handles[i] == 12)
			revoked_12 = true;
		if(fake.numbers[i] == SYSCALL_CAP_CLOSE && fake.handles[i] == 12)
			closed_12 = true;
	}
	return check(revoked_11 && closed_12 && !revoked_12,
		"close-stage retry does not revoke an invalid source handle");
}

static int reservation_test(void) {
	memset(&fake, 0, sizeof(fake));
	zero_experimental_registry_actor_t actor;
	zero_experimental_registry_actor_init(&actor, 1, 2);
	zero_experimental_registry_actor_enrollment_t item = enrollment(30);
	if(check(zero_experimental_registry_actor_enroll(&actor, &item) == REGISTRY_OK,
			"enroll for reservation test")) return 1;
	for(size_t i = 0; i < ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_CLEANUP_DEBTS; i++)
		actor.cleanup_debts[i].handle = 100 + i;
	if(check(zero_experimental_registry_actor_unenroll(&actor, item.identity)
			== REGISTRY_RESOURCE_EXHAUSTED,
			"full debt rejects mutation before ownership removal")) return 1;
	bool actor_owned = actor.enrollments[0].occupied;
	bool core_owned = false;
	for(size_t i = 0; i < REGISTRY_MAX_ENROLLMENTS; i++)
		if(actor.core.enrollments[i].occupied
				&& actor.core.enrollments[i].identity == item.identity)
			core_owned = true;
	return check(actor_owned && core_owned && fake.count == 0,
		"reservation failure preserves actor and core ownership");
}

static int scratch_ownership_test(void) {
	memset(&fake, 0, sizeof(fake));
	zero_experimental_registry_actor_t actor;
	zero_experimental_registry_actor_init(&actor, 1, 2);
	zero_experimental_registry_actor_enrollment_t first = enrollment(40);
	zero_experimental_registry_actor_enrollment_t second = enrollment(41);
	second.process_install_capability++;
	second.request_receive_endpoint++;
	second.reply_send_endpoint++;
	second.descriptor_slice++;
	second.descriptor_memory++;
	second.descriptor_token++;
	if(check(zero_experimental_registry_actor_enroll(&actor, &first) == REGISTRY_OK,
			"first scratch owner enrolls")) return 1;
	if(check(zero_experimental_registry_actor_enroll(&actor, &second)
			== REGISTRY_INVALID_ARGUMENT,
			"active enrollments cannot share scratch")) return 1;
	if(check(zero_experimental_registry_actor_unenroll(&actor, first.identity)
			== REGISTRY_OK, "first scratch owner unenrolls")) return 1;
	return check(zero_experimental_registry_actor_enroll(&actor, &second) == REGISTRY_OK,
		"scratch is reusable after unenroll cleanup");
}

int main(void) {
	return invalid_contract_rejected_test() || publication_contract_mismatch_test()
		|| source_fault_test() || reservation_test() || scratch_ownership_test();
}
