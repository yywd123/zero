#pragma once

#include <stdint.h>

#define INTEGRATION_TEST_MANIFEST_MAGIC 0x464d545aU
/* This internal format is experimental; zero is not a published schema version. */
#define INTEGRATION_TEST_MANIFEST_VERSION 0U
#define INTEGRATION_TEST_MANIFEST_MAX_ITERATIONS 100000U

typedef enum integration_test_profile_id {
	INTEGRATION_TEST_PROFILE_ACTIVE = 0,
	INTEGRATION_TEST_PROFILE_ACTIVE_DEVICE,
	INTEGRATION_TEST_PROFILE_ENDPOINT,
	INTEGRATION_TEST_PROFILE_WAIT_OPERATION,
	INTEGRATION_TEST_PROFILE_WAITSET,
	INTEGRATION_TEST_PROFILE_CALL_COMPLETION,
	INTEGRATION_TEST_PROFILE_DEVICE_V1_REGRESSION,
	INTEGRATION_TEST_PROFILE_COUNT,
} integration_test_profile_id_t;

typedef struct integration_test_manifest_header {
	uint32_t magic;
	uint16_t version;
	uint16_t header_size;
	uint32_t total_size;
	uint32_t iterations;
	uint32_t seed;
	uint32_t inject_mask;
	uint32_t profile_id;
	uint32_t reserved;
} integration_test_manifest_header_t;

struct integration_test_runtime_config {
	uint32_t iterations;
	uint32_t seed;
	uint32_t inject_mask;
	integration_test_profile_id_t profile_id;
};
typedef struct integration_test_runtime_config integration_test_runtime_config_t;

static_assert(sizeof(integration_test_manifest_header_t) == 32,
	"integration test manifest experimental layout changed");
