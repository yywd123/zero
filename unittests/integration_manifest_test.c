#include <integration/manifest.h>

#include "test.h"

static const char valid_manifest[] =
	"profile=active\n"
	"iterations=2\n"
	"seed=7\n"
	"inject_mask=0\n"
	"payload_id=ring3-smoke-flat-v1\n"
	"payload_size=3\n"
	"payload_sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";

static integration_test_manifest_test_backend_t manifest_backend(
		const void *manifest, size_t manifest_length,
		const void *payload, size_t payload_length) {
	return (integration_test_manifest_test_backend_t) {
		.manifest = manifest,
		.manifest_length = manifest_length,
		.payload = payload,
		.payload_length = payload_length,
		.manifest_range_valid = true,
		.payload_range_valid = true,
	};
}

bool integration_manifest_test(void) {
	static const uint8_t payload[] = {1, 2, 3};
	integration_test_manifest_test_reset();
	integration_test_manifest_test_backend_t backend = manifest_backend(
		valid_manifest, sizeof(valid_manifest) - 1, payload, sizeof(payload));
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_runtime_config() == NULL);
	size_t payload_length = 1;
	TEST_CHECK(integration_test_runtime_payload(&payload_length) == NULL
		&& payload_length == 0);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == 0);
	const integration_test_runtime_config_t *config =
		integration_test_runtime_config();
	TEST_CHECK(config && config->iterations == 2 && config->seed == 7
		&& config->inject_mask == 0
		&& config->profile_id == INTEGRATION_TEST_PROFILE_ACTIVE);
	TEST_CHECK(integration_test_runtime_payload(&payload_length) == payload
		&& payload_length == sizeof(payload));
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EALREADY);

	integration_test_manifest_test_reset();
	backend = manifest_backend(valid_manifest, sizeof(valid_manifest) - 1,
		payload, sizeof(payload) - 1);
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EINVAL
		&& integration_test_runtime_config() == NULL);
	backend.payload_length = sizeof(payload);
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == 0);

	integration_test_manifest_test_reset();
	backend = manifest_backend(valid_manifest, sizeof(valid_manifest) - 1,
		payload, sizeof(payload));
	backend.manifest_range_valid = false;
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EINVAL);
	backend.manifest_range_valid = true;
	backend.payload_range_valid = false;
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EINVAL);
	backend.payload_range_valid = true;
	backend.manifest = NULL;
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EINVAL);

	integration_test_manifest_test_reset();
	return true;
}
