#include <integration/manifest.h>

#include <boot/environment.h>
#include <kernel/paging.h>
#include <mm/vmem.h>
#include <utils/boot_cmdline.h>
#include <utils/memutils.h>
#include <utils/string.h>

typedef struct integration_test_runtime_state {
	integration_test_runtime_config_t config;
	const void *payload;
	size_t payload_length;
} integration_test_runtime_state_t;

static integration_test_runtime_state_t g_runtime_state;
static bool g_runtime_state_ready;

#ifdef ZERO_HOST_TEST
#define TEST_MANIFEST_PHYSICAL MEM_4K
#define TEST_PAYLOAD_PHYSICAL (2 * MEM_4K)
static integration_test_manifest_test_backend_t g_test_backend;
static bool g_test_backend_active;
#endif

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

static int manifest_parse_decimal(const boot_cmdline_kv_t *record,
	uint64_t *value) {
	if(record->value_length == 0) return -EINVAL;
	uint64_t parsed = 0;
	for(size_t index = 0; index < record->value_length; ++index) {
		char digit = record->value[index];
		if(digit < '0' || digit > '9') return -EINVAL;
		if(parsed > (UINT64_MAX - (uint64_t)(digit - '0')) / 10)
			return -EINVAL;
		parsed = parsed * 10 + (uint64_t)(digit - '0');
	}
	*value = parsed;
	return 0;
}

static bool manifest_digest_is_valid(const boot_cmdline_kv_t *record) {
	if(record->value_length != 64) return false;
	for(size_t index = 0; index < record->value_length; ++index) {
		char value = record->value[index];
		if(!((value >= '0' && value <= '9')
				|| (value >= 'a' && value <= 'f')))
			return false;
	}
	return true;
}

static int physical_view_alias(const boot_payload_view_t *view,
		const void **out_alias) {
	if(!view || !out_alias || view->physical_start == 0
			|| (view->physical_start & MEM_4KMASK) != 0
			|| view->byte_length == 0 || view->page_count == 0
			|| view->page_count > (SIZE_MAX >> MEM_4KSHIFT))
		return -EINVAL;
	size_t page_bytes = (size_t)view->page_count << MEM_4KSHIFT;
	if(view->byte_length > page_bytes) return -EINVAL;
#ifdef ZERO_HOST_TEST
	if(g_test_backend_active) {
		if(view->physical_start == TEST_MANIFEST_PHYSICAL) {
			if(!g_test_backend.manifest_range_valid) return -EINVAL;
			*out_alias = g_test_backend.manifest;
			return *out_alias ? 0 : -ENOENT;
		}
		if(view->physical_start == TEST_PAYLOAD_PHYSICAL) {
			if(!g_test_backend.payload_range_valid) return -EINVAL;
			*out_alias = g_test_backend.payload;
			return *out_alias ? 0 : -ENOENT;
		}
		return -EINVAL;
	}
#endif
	if(!paging_physical_range_in_direct_map_window(
			view->physical_start, page_bytes))
		return -EINVAL;
	*out_alias = (const void *)vmem_higher_half(view->physical_start);
	return 0;
}

static int manifest_parse_profile(const boot_cmdline_kv_t *record,
	integration_test_profile_id_t *profile) {
	static const char *const names[] = {
		"active", "active-device-only", "endpoint-only", "wait-operation-only",
		"phase6-waitset", "phase6-call-completion",
	};
	for(uint32_t index = 0; index < INTEGRATION_TEST_PROFILE_COUNT; ++index) {
		if(manifest_value_is(record, names[index])) {
			*profile = (integration_test_profile_id_t)index;
			return 0;
		}
	}
	return -EINVAL;
}

static int manifest_parse_terminal_policy(const boot_cmdline_kv_t *record,
		integration_test_terminal_policy_t *policy) {
	if(manifest_value_is(record, "exit")) {
		*policy = INTEGRATION_TEST_TERMINAL_EXIT;
		return 0;
	}
	if(manifest_value_is(record, "hang-on-fault")) {
		*policy = INTEGRATION_TEST_TERMINAL_HANG_ON_FAULT;
		return 0;
	}
	return -EINVAL;
}

static int manifest_parse_injection(const boot_cmdline_kv_t *record,

		uint32_t *mask) {
	static const struct {
		const char *name;
		uint32_t bit;
	} injections[] = {
		{ "boundary", BIT(0) },
		{ "sched-prepare", BIT(1) },
		{ "sched-commit", BIT(2) },
		{ "ap-partial-start-fatal", BIT(7) },
		{ "fatal-stop", BIT(31) },
		{ "phase4-resource-child-quota", BIT(0) },
		{ "phase4-resource-process-quota", BIT(1) },
		{ "phase4-thread-stack", BIT(2) },
		{ "phase4-thread-revalidate", BIT(3) },
		{ "phase4-thread-cap-install", BIT(4) },
		{ "phase4-endpoint-domain", BIT(5) },
		{ "phase4-endpoint-owner-bind", BIT(6) },
		{ "phase4-endpoint-cap-install", BIT(7) },
		{ "phase4-wait-target-death", BIT(8) },
		{ "phase4-wait-revoke", BIT(9) },
	};
	if(record->value_length < 2 || record->value[0] != '['
			|| record->value[record->value_length - 1] != ']') return -EINVAL;
	if(record->value_length == 2) {
		*mask = 0;
		return 0;
	}
	size_t start = 1;
	size_t limit = record->value_length - 1;
	uint32_t result = 0;
	while(start < limit) {
		size_t end = start;
		while(end < limit && record->value[end] != ',') ++end;
		if(end == start) return -EINVAL;
		bool found = false;
		for(size_t index = 0; index < sizeof(injections) / sizeof(injections[0]); ++index) {
			size_t length = strlen(injections[index].name);
			if(length == end - start
					&& memcmp(record->value + start, injections[index].name, length) == 0) {
				if(result & injections[index].bit) return -EINVAL;
				result |= injections[index].bit;
				found = true;
				break;
			}
		}
		if(!found) return -EINVAL;
		start = end < limit ? end + 1 : end;
	}
	*mask = result;
	return 0;
}

int integration_test_manifest_import_boot_payload(void) {
	if(g_runtime_state_ready) return -EALREADY;
	boot_payload_view_t manifest_view;
#ifdef ZERO_HOST_TEST
	if(g_test_backend_active) {
		manifest_view = (boot_payload_view_t) {
			.physical_start = TEST_MANIFEST_PHYSICAL,
			.byte_length = g_test_backend.manifest_length,
			.page_count = 1,
		};
	} else
#endif
	if(boot_env_boot_payload_view(&manifest_view) != 0)
		return -EINVAL;
	if(manifest_view.byte_length == 0
			|| manifest_view.byte_length > 64 * MEM_1K)
		return -EINVAL;
	const void *manifest_alias;
	if(physical_view_alias(&manifest_view, &manifest_alias) != 0) return -EINVAL;
	const char *manifest = manifest_alias;
	integration_test_runtime_state_t candidate = {0};
	bool have_iterations = false;
	bool have_seed = false;
	bool have_inject = false;
	bool have_profile = false;
	bool have_terminal_policy = false;
	bool have_payload_id = false;
	bool have_payload_size = false;
	bool have_payload_sha256 = false;
	size_t declared_payload_size = 0;
	size_t offset = 0;
	boot_cmdline_kv_t record;
	int parsed;
	while((parsed = boot_cmdline_next_kv(manifest, manifest_view.byte_length, &offset,
			&record)) > 0) {
		if(manifest_key_is(&record, "iterations")) {
			uint64_t value;
			if(have_iterations || manifest_parse_uint(&record, &value) != 0
					|| value == 0 || value > INTEGRATION_TEST_MANIFEST_MAX_ITERATIONS)
				return -EINVAL;
			candidate.config.iterations = (uint32_t)value;
			have_iterations = true;
		} else if(manifest_key_is(&record, "seed")) {
			uint64_t value;
			if(have_seed || manifest_parse_uint(&record, &value) != 0
					|| value > UINT32_MAX) return -EINVAL;
			candidate.config.seed = (uint32_t)value;
			have_seed = true;
		} else if(manifest_key_is(&record, "inject")) {
			if(have_inject || manifest_parse_injection(&record,
					&candidate.config.inject_mask) != 0) return -EINVAL;
			have_inject = true;
		} else if(manifest_key_is(&record, "profile")) {
			if(have_profile
					|| manifest_parse_profile(&record,
						&candidate.config.profile_id) != 0)
				return -EINVAL;
			have_profile = true;
		} else if(manifest_key_is(&record, "terminal_policy")) {
			if(have_terminal_policy
					|| manifest_parse_terminal_policy(&record,
						&candidate.config.terminal_policy) != 0)
				return -EINVAL;
			have_terminal_policy = true;
		} else if(manifest_key_is(&record, "payload_id")) {
			if(have_payload_id || !manifest_value_is(&record,
					INTEGRATION_TEST_RUNTIME_PAYLOAD_ID))
				return -EINVAL;
			have_payload_id = true;
		} else if(manifest_key_is(&record, "payload_size")) {
			uint64_t value;
			if(have_payload_size || manifest_parse_decimal(&record, &value) != 0
					|| value == 0
					|| value > INTEGRATION_TEST_RUNTIME_PAYLOAD_MAX_SIZE)
				return -EINVAL;
			declared_payload_size = (size_t)value;
			have_payload_size = true;
		} else if(manifest_key_is(&record, "payload_sha256")) {
			if(have_payload_sha256 || !manifest_digest_is_valid(&record))
				return -EINVAL;
			have_payload_sha256 = true;
		} else if(!manifest_key_has_prefix(&record, "cfg.")) {
			return -EINVAL;
		}
	}
	if(parsed < 0 || !have_iterations || !have_seed || !have_inject
			|| !have_profile || !have_terminal_policy || !have_payload_id || !have_payload_size
			|| !have_payload_sha256)
		return -EINVAL;
	if(candidate.config.inject_mask & ~INTEGRATION_TEST_ALLOWED_INJECT_MASK)
		return -EINVAL;
	boot_payload_view_t runtime_view;
#ifdef ZERO_HOST_TEST
	if(g_test_backend_active) {
		runtime_view = (boot_payload_view_t) {
			.physical_start = TEST_PAYLOAD_PHYSICAL,
			.byte_length = g_test_backend.payload_length,
			.page_count = 1,
		};
	} else
#endif
	if(boot_env_runtime_payload_view(&runtime_view) != 0)
		return -EINVAL;
	if(runtime_view.byte_length == 0
			|| runtime_view.byte_length != declared_payload_size)
		return -EINVAL;
	if(physical_view_alias(&runtime_view, &candidate.payload) != 0) return -EINVAL;
	candidate.payload_length = runtime_view.byte_length;
	g_runtime_state = candidate;
	g_runtime_state_ready = true;
	return 0;
}

const integration_test_runtime_config_t *integration_test_runtime_config(void) {
	return g_runtime_state_ready ? &g_runtime_state.config : NULL;
}

const void *integration_test_runtime_payload(size_t *out_length) {
	if(out_length) *out_length = 0;
	if(!g_runtime_state_ready) return NULL;
	if(out_length) *out_length = g_runtime_state.payload_length;
	return g_runtime_state.payload;
}

bool integration_test_injection_enabled(uint32_t mask) {
	const integration_test_runtime_config_t *config =
		integration_test_runtime_config();
	return config && (config->inject_mask & mask) != 0;
}

#ifdef ZERO_HOST_TEST
void integration_test_manifest_test_reset(void) {
	memset(&g_runtime_state, 0, sizeof(g_runtime_state));
	g_runtime_state_ready = false;
	memset(&g_test_backend, 0, sizeof(g_test_backend));
	g_test_backend_active = false;
}

void integration_test_manifest_set_test_backend(
		const integration_test_manifest_test_backend_t *backend) {
	if(backend) {
		g_test_backend = *backend;
		g_test_backend_active = true;
	} else {
		memset(&g_test_backend, 0, sizeof(g_test_backend));
		g_test_backend_active = false;
	}
}
#endif
