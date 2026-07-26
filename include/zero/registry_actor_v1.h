#pragma once

#include <zero/registry_runtime_v1.h>

#define ZERO_REGISTRY_ACTOR_V1_MAX_ENROLLMENTS 4U
#define ZERO_REGISTRY_ACTOR_V1_MAX_CLEANUP_DEBTS 48U
#define ZERO_REGISTRY_CHILD_BOOTSTRAP_V1_MAGIC 0x5a524342U
#define ZERO_REGISTRY_CHILD_ROLE_PROVIDER 1U
#define ZERO_REGISTRY_CHILD_ROLE_CLIENT 2U
#define ZERO_REGISTRY_CHILD_ROLE_PROVIDER_RESTART 3U
#define ZERO_REGISTRY_CHILD_ROLE_CLIENT_NEW 4U

typedef struct zero_registry_child_bootstrap_v1 {
	uint32_t magic;
	uint16_t version;
	uint16_t role;
	uint64_t request_send_endpoint;
	uint64_t reply_receive_endpoint;
	uint64_t descriptor_token;
	uint64_t expected_generation;
	uint64_t control_address;
	uint64_t reserved[2];
} zero_registry_child_bootstrap_v1_t;

static_assert(sizeof(zero_registry_child_bootstrap_v1_t) == 64);

typedef struct zero_registry_actor_v1_enrollment {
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
} zero_registry_actor_v1_enrollment_t;

typedef struct zero_registry_actor_v1_cleanup_debt {
	uint64_t handle;
	uint64_t source_handle;
	uint8_t operation;
	uint8_t stage;
} zero_registry_actor_v1_cleanup_debt_t;

typedef struct zero_registry_actor_v1 {
	registry_v1_t core;
	zero_registry_v1_backend_t backend;
	zero_registry_actor_v1_enrollment_t
		enrollments[ZERO_REGISTRY_ACTOR_V1_MAX_ENROLLMENTS];
	alignas(8) uint8_t descriptor_snapshot[REGISTRY_V1_DESCRIPTOR_MAX];
	registry_v1_dispatch_tx_t dispatch_transaction;
	registry_v1_dispatch_output_t dispatch_output;
	zero_registry_actor_v1_cleanup_debt_t
		cleanup_debts[ZERO_REGISTRY_ACTOR_V1_MAX_CLEANUP_DEBTS];
	uint64_t resource_domain;
	bool dispatching;
	bool failed;
} zero_registry_actor_v1_t;

void zero_registry_actor_v1_init(zero_registry_actor_v1_t *actor,
	uint64_t epoch, uint64_t resource_domain);
registry_v1_status_t zero_registry_actor_v1_enroll(
	zero_registry_actor_v1_t *actor,
	const zero_registry_actor_v1_enrollment_t *enrollment);
registry_v1_status_t zero_registry_actor_v1_provider_dead(
	zero_registry_actor_v1_t *actor, uint64_t identity, uint16_t reason);
registry_v1_status_t zero_registry_actor_v1_unenroll(
	zero_registry_actor_v1_t *actor, uint64_t identity);
int zero_registry_actor_v1_maintenance(zero_registry_actor_v1_t *actor);
int zero_registry_actor_v1_process_one(zero_registry_actor_v1_t *actor,
	uint64_t identity);
__attribute__((noreturn)) void zero_registry_actor_v1_loop(
	zero_registry_actor_v1_t *actor, uint64_t identity);
