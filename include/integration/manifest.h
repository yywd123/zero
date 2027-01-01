#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <kernel/integration_test.h>

#define INTEGRATION_TEST_MANIFEST_MAX_ITERATIONS 100000U
#define INTEGRATION_TEST_RUNTIME_PAYLOAD_ID "ring3-smoke-flat-v1"
#define INTEGRATION_TEST_RUNTIME_PAYLOAD_MAX_SIZE (64U * 1024U)
#define INTEGRATION_TEST_INJECTION_FORMAT_MAX 128U

typedef struct integration_test_injection_set {
	integration_test_injection_id_t items[INTEGRATION_TEST_INJECTION_COUNT];
	size_t count;
} integration_test_injection_set_t;

typedef enum integration_test_profile_id {
	INTEGRATION_TEST_PROFILE_ACTIVE = 0,
	INTEGRATION_TEST_PROFILE_ACTIVE_DEVICE,
	INTEGRATION_TEST_PROFILE_ENDPOINT,
	INTEGRATION_TEST_PROFILE_WAIT_OPERATION,
	INTEGRATION_TEST_PROFILE_WAITSET,
	INTEGRATION_TEST_PROFILE_CALL_COMPLETION,
	INTEGRATION_TEST_PROFILE_ROOT_BOOTSTRAP,
	INTEGRATION_TEST_PROFILE_VTD_FAULT,
	INTEGRATION_TEST_PROFILE_VTD_FAULT_FATAL,
	INTEGRATION_TEST_PROFILE_XHCI_PROBE,
	INTEGRATION_TEST_PROFILE_COUNT,
} integration_test_profile_id_t;

typedef enum integration_test_terminal_policy {
	INTEGRATION_TEST_TERMINAL_EXIT = 0,
	INTEGRATION_TEST_TERMINAL_HANG_ON_FAULT,
} integration_test_terminal_policy_t;

struct integration_test_runtime_config {
	uint32_t iterations;
	uint32_t seed;
	integration_test_injection_set_t injections;
	integration_test_profile_id_t profile_id;
	integration_test_terminal_policy_t terminal_policy;
};

int integration_test_manifest_import_boot_payload(void);
const integration_test_runtime_config_t *integration_test_runtime_config(void);
const void *integration_test_runtime_payload(size_t *out_length);
bool integration_test_injection_enabled(integration_test_injection_id_t id);
bool integration_test_injections_format(
	const integration_test_injection_set_t *injections,
	char *buffer, size_t capacity);

#ifdef ZERO_HOST_TEST
typedef struct integration_test_manifest_test_backend {
	const void *manifest;
	size_t manifest_length;
	const void *payload;
	size_t payload_length;
	bool manifest_range_valid;
	bool payload_range_valid;
} integration_test_manifest_test_backend_t;

void integration_test_manifest_test_reset(void);
void integration_test_manifest_set_test_backend(
	const integration_test_manifest_test_backend_t *backend);
#endif
