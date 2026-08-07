#pragma once

#include <stdint.h>

#define INTEGRATION_TEST_MANIFEST_MAGIC 0x464d545aU
#define INTEGRATION_TEST_MANIFEST_VERSION 1U
#define INTEGRATION_TEST_MANIFEST_MAX_ITERATIONS 100000U

typedef struct integration_test_manifest_header {
	uint32_t magic;
	uint16_t version;
	uint16_t header_size;
	uint32_t total_size;
	uint32_t iterations;
	uint32_t seed;
	uint32_t inject_mask;
	uint32_t reserved;
} integration_test_manifest_header_t;

struct integration_test_runtime_config {
	uint32_t iterations;
	uint32_t seed;
	uint32_t inject_mask;
};
typedef struct integration_test_runtime_config integration_test_runtime_config_t;

static_assert(sizeof(integration_test_manifest_header_t) == 28,
	"integration test manifest v1 layout changed");
