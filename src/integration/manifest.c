#include <integration/manifest.h>

#include <boot/environment.h>
#include <kernel/integration_test.h>
#include <utils/memutils.h>

static integration_test_runtime_config_t g_runtime_config;
static bool g_runtime_config_ready;

int integration_test_manifest_import_boot_payload(void) {
	if(g_runtime_config_ready)
		return -EALREADY;
	size_t payload_length = 0;
	const void *payload = boot_env_boot_payload(&payload_length);
	if(!payload || payload_length != sizeof(integration_test_manifest_header_t))
		return -EINVAL;
	integration_test_manifest_header_t header;
	memcpy(&header, payload, sizeof(header));
	if(header.magic != INTEGRATION_TEST_MANIFEST_MAGIC
			|| header.version != INTEGRATION_TEST_MANIFEST_VERSION
			|| header.header_size != sizeof(header)
			|| header.total_size != sizeof(header)
			|| header.iterations == 0
			|| header.iterations > INTEGRATION_TEST_MANIFEST_MAX_ITERATIONS
			|| header.profile_id >= INTEGRATION_TEST_PROFILE_COUNT
			|| header.reserved != 0)
		return -EINVAL;
#if !ZERO_DEVICE_V1_REGRESSION
	if(header.profile_id == INTEGRATION_TEST_PROFILE_DEVICE_V1_REGRESSION)
		return -EINVAL;
#endif
	uint32_t allowed_mask = TEST_INJECT_BOUNDARY | TEST_INJECT_SCHED_PREPARE
		| TEST_INJECT_SCHED_COMMIT | TEST_INJECT_AHCI_CMD_TABLE_ALLOC
		| TEST_INJECT_AHCI_IDENTIFY_ALLOC | TEST_INJECT_AHCI_POST_SUBMIT_TIMEOUT
		| TEST_INJECT_AP_PARTIAL_START_FATAL
		| TEST_INJECT_AHCI_SKIP_QUIESCE_FAILURE | 0x80000000U;
	if(header.inject_mask & ~allowed_mask)
		return -EINVAL;
	g_runtime_config = (integration_test_runtime_config_t) {
		.iterations = header.iterations,
		.seed = header.seed,
		.inject_mask = header.inject_mask,
		.profile_id = header.profile_id,
	};
	g_runtime_config_ready = true;
	return 0;
}

const integration_test_runtime_config_t *integration_test_runtime_config(void) {
	return g_runtime_config_ready ? &g_runtime_config : NULL;
}

bool integration_test_injection_enabled(uint32_t mask) {
	const integration_test_runtime_config_t *config =
		integration_test_runtime_config();
	return config && (config->inject_mask & mask) != 0;
}
