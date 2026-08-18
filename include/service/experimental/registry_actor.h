#pragma once

#include <service/experimental/registry.h>
#include <service/experimental/registry_runtime.h>

#define ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS 4U
#define ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_CLEANUP_DEBTS 48U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_MAGIC 0x5a524342U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_BOOTSTRAP_VERSION 1U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER 1U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_CLIENT 2U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_PROVIDER_RESTART 3U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_CLIENT_NEW 4U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_CLIENT 5U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_STALE_CLIENT 6U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_CLIENT_SECOND 7U
#define ZERO_EXPERIMENTAL_REGISTRY_CHILD_ROLE_SERIAL_MALFORMED 8U

typedef struct zero_experimental_registry_child_bootstrap {
	uint32_t magic;
	uint16_t version;
	uint16_t role;
	uint64_t request_send_endpoint;
	uint64_t reply_receive_endpoint;
	uint64_t descriptor_token;
	uint64_t expected_generation;
	uint64_t control_address;
	uint64_t reserved[2];
} zero_experimental_registry_child_bootstrap_t;

static_assert(sizeof(zero_experimental_registry_child_bootstrap_t) == 64);

typedef struct zero_experimental_registry_actor_enrollment {
	zero_experimental_contract_identity_t contract_identity;
	uint64_t identity;
	uint64_t process_install_capability;
	uint64_t request_receive_endpoint;
	uint64_t reply_send_endpoint;
	uint64_t descriptor_slice;
	uint64_t descriptor_memory;
	uint64_t descriptor_token;
	uintptr_t descriptor_scratch_address;
	size_t descriptor_size;
	bool provider;
	bool occupied;
} zero_experimental_registry_actor_enrollment_t;

typedef struct zero_experimental_registry_actor_cleanup_debt {
	uint64_t handle;
	uint64_t source_handle;
	uint8_t operation;
	uint8_t stage;
} zero_experimental_registry_actor_cleanup_debt_t;

typedef struct zero_experimental_registry_actor {
	registry_t core;
	zero_experimental_registry_backend_t backend;
	zero_experimental_registry_actor_enrollment_t
		enrollments[ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_ENROLLMENTS];
	alignas(8) uint8_t descriptor_snapshot[ZERO_EXPERIMENTAL_REGISTRY_WIRE_V1_DESCRIPTOR_MAX];
	registry_dispatch_tx_t dispatch_transaction;
	registry_dispatch_output_t dispatch_output;
	zero_experimental_registry_actor_cleanup_debt_t
		cleanup_debts[ZERO_EXPERIMENTAL_REGISTRY_ACTOR_MAX_CLEANUP_DEBTS];
	uint64_t resource_domain;
	bool dispatching;
	bool failed;
} zero_experimental_registry_actor_t;

void zero_experimental_registry_actor_init(zero_experimental_registry_actor_t *actor,
	uint64_t epoch, uint64_t resource_domain);
registry_status_t zero_experimental_registry_actor_enroll(
	zero_experimental_registry_actor_t *actor,
	const zero_experimental_registry_actor_enrollment_t *enrollment);
registry_status_t zero_experimental_registry_actor_provider_dead(
	zero_experimental_registry_actor_t *actor, uint64_t identity, uint16_t reason);
registry_status_t zero_experimental_registry_actor_unenroll(
	zero_experimental_registry_actor_t *actor, uint64_t identity);
int zero_experimental_registry_actor_maintenance(zero_experimental_registry_actor_t *actor);
int zero_experimental_registry_actor_process_one(zero_experimental_registry_actor_t *actor,
	uint64_t identity);
__attribute__((noreturn)) void zero_experimental_registry_actor_loop(
	zero_experimental_registry_actor_t *actor, uint64_t identity);
