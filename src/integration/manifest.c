#include <integration/manifest.h>

#include <boot/environment.h>
#include <kernel/integration_test.h>
#include <utils/boot_cmdline.h>
#include <utils/memutils.h>
#include <utils/string.h>

static integration_test_runtime_config_t g_runtime_config;
static bool g_runtime_config_ready;

static bool manifest_key_is(const boot_cmdline_kv_t *record, const char *key) {
	size_t length = strlen(key);
	return record->key_length == length
		&& memcmp(record->key, key, length) == 0;
}

static bool manifest_key_has_prefix(const boot_cmdline_kv_t *record,
	const char *prefix) {
	size_t length = strlen(prefix);
	return record->key_length >= length
		&& memcmp(record->key, prefix, length) == 0;
}

static bool manifest_value_is(const boot_cmdline_kv_t *record,
	const char *value) {
	size_t length = strlen(value);
	return record->value_length == length
		&& memcmp(record->value, value, length) == 0;
}

static int manifest_parse_uint(const boot_cmdline_kv_t *record,
	uint64_t *value) {
	return boot_cmdline_parse_uint(record->value, record->value_length, value);
}

static int manifest_parse_profile(const boot_cmdline_kv_t *record,
	integration_test_profile_id_t *profile) {
	static const char *const names[] = {
		"active", "active-device-only", "endpoint-only", "wait-operation-only",
		"phase6-waitset", "phase6-call-completion", "device-v1-regression",
	};
	for(uint32_t index = 0; index < INTEGRATION_TEST_PROFILE_COUNT; ++index) {
		if(manifest_value_is(record, names[index])) {
			*profile = (integration_test_profile_id_t)index;
			return 0;
		}
	}
	return -EINVAL;
}

int integration_test_manifest_import_boot_payload(void) {
	if(g_runtime_config_ready) return -EALREADY;
	size_t payload_length = 0;
	const char *payload = boot_env_boot_payload(&payload_length);
	if(!payload || !payload_length || payload_length > 64 * MEM_1K) return -EINVAL;
	integration_test_runtime_config_t config = {0};
	bool have_iterations = false;
	bool have_seed = false;
	bool have_inject_mask = false;
	bool have_profile = false;
	size_t offset = 0;
	boot_cmdline_kv_t record;
	int parsed;
	while((parsed = boot_cmdline_next_kv(payload, payload_length, &offset,
			&record)) > 0) {
		if(manifest_key_is(&record, "iterations")) {
			uint64_t value;
			if(have_iterations || manifest_parse_uint(&record, &value) != 0
					|| value == 0 || value > INTEGRATION_TEST_MANIFEST_MAX_ITERATIONS)
				return -EINVAL;
			config.iterations = (uint32_t)value;
			have_iterations = true;
		} else if(manifest_key_is(&record, "seed")) {
			uint64_t value;
			if(have_seed || manifest_parse_uint(&record, &value) != 0
					|| value > UINT32_MAX) return -EINVAL;
			config.seed = (uint32_t)value;
			have_seed = true;
		} else if(manifest_key_is(&record, "inject_mask")) {
			uint64_t value;
			if(have_inject_mask || manifest_parse_uint(&record, &value) != 0
					|| value > UINT32_MAX) return -EINVAL;
			config.inject_mask = (uint32_t)value;
			have_inject_mask = true;
		} else if(manifest_key_is(&record, "profile")) {
			if(have_profile || manifest_parse_profile(&record, &config.profile_id) != 0)
				return -EINVAL;
			have_profile = true;
		} else if(!manifest_key_has_prefix(&record, "cfg.")) {
			return -EINVAL;
		}
	}
	if(parsed < 0 || !have_iterations || !have_seed || !have_inject_mask || !have_profile)
		return -EINVAL;
#if !ZERO_DEVICE_V1_REGRESSION
	if(config.profile_id == INTEGRATION_TEST_PROFILE_DEVICE_V1_REGRESSION)
		return -EINVAL;
#endif
	uint32_t allowed_mask = TEST_INJECT_BOUNDARY | TEST_INJECT_SCHED_PREPARE
		| TEST_INJECT_SCHED_COMMIT | TEST_INJECT_AHCI_CMD_TABLE_ALLOC
		| TEST_INJECT_AHCI_IDENTIFY_ALLOC | TEST_INJECT_AHCI_POST_SUBMIT_TIMEOUT
		| TEST_INJECT_AP_PARTIAL_START_FATAL
		| TEST_INJECT_AHCI_SKIP_QUIESCE_FAILURE | 0x80000000U;
	if(config.inject_mask & ~allowed_mask) return -EINVAL;
	g_runtime_config = config;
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
