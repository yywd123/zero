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

static const char *const injection_names[INTEGRATION_TEST_INJECTION_COUNT] = {
	[INTEGRATION_TEST_INJECTION_BOUNDARY] = "boundary",
	[INTEGRATION_TEST_INJECTION_SCHED_PREPARE] = "sched-prepare",
	[INTEGRATION_TEST_INJECTION_SCHED_COMMIT] = "sched-commit",
	[INTEGRATION_TEST_INJECTION_AP_PARTIAL_START_FATAL] =
		"ap-partial-start-fatal",
	[INTEGRATION_TEST_INJECTION_FATAL_OWNER_NMI] = "fatal-owner-nmi",
	[INTEGRATION_TEST_INJECTION_FATAL_UART_BUSY] = "fatal-uart-busy",
	[INTEGRATION_TEST_INJECTION_FATAL_STOP] = "fatal-stop",
};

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
	if(manifest_value_is(record, "active"))
		*profile = INTEGRATION_TEST_PROFILE_ACTIVE;
	else if(manifest_value_is(record, "endpoint-only"))
		*profile = INTEGRATION_TEST_PROFILE_ENDPOINT;
	else if(manifest_value_is(record, "wait-operation-only"))
		*profile = INTEGRATION_TEST_PROFILE_WAIT_OPERATION;
	else if(manifest_value_is(record, "phase6-waitset"))
		*profile = INTEGRATION_TEST_PROFILE_WAITSET;
	else if(manifest_value_is(record, "phase6-call-completion"))
		*profile = INTEGRATION_TEST_PROFILE_CALL_COMPLETION;
	else if(manifest_value_is(record, "root-bootstrap-only"))
		*profile = INTEGRATION_TEST_PROFILE_ROOT_BOOTSTRAP;
	else if(manifest_value_is(record, "vtd-fault-only"))
		*profile = INTEGRATION_TEST_PROFILE_VTD_FAULT;
	else if(manifest_value_is(record, "vtd-fault-fatal-only"))
		*profile = INTEGRATION_TEST_PROFILE_VTD_FAULT_FATAL;
	else if(manifest_value_is(record, "xhci-probe-only"))
		*profile = INTEGRATION_TEST_PROFILE_XHCI_PROBE;
	else
		return -EINVAL;
	return 0;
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
		integration_test_injection_set_t *injections) {
	if(record->value[-1] != '=') return -EINVAL;
	if(record->value_length < 2 || record->value[0] != '['
			|| record->value[record->value_length - 1] != ']') return -EINVAL;
	if(record->value_length == 2) {
		injections->count = 0;
		return 0;
	}
	if(record->value[record->value_length - 2] == ',') return -EINVAL;
	size_t start = 1;
	size_t limit = record->value_length - 1;
	while(start < limit) {
		size_t end = start;
		while(end < limit && record->value[end] != ',') ++end;
		if(end == start) return -EINVAL;
		integration_test_injection_id_t found = INTEGRATION_TEST_INJECTION_COUNT;
		for(size_t index = 0; index < INTEGRATION_TEST_INJECTION_COUNT; ++index) {
			size_t length = strlen(injection_names[index]);
			if(length == end - start
					&& memcmp(record->value + start, injection_names[index], length) == 0) {
				found = (integration_test_injection_id_t)index;
				break;
			}
		}
		if(found == INTEGRATION_TEST_INJECTION_COUNT
				|| injections->count == INTEGRATION_TEST_INJECTION_COUNT)
			return -EINVAL;
		for(size_t index = 0; index < injections->count; ++index) {
			if(injections->items[index] == found) return -EINVAL;
		}
		injections->items[injections->count++] = found;
		start = end < limit ? end + 1 : end;
	}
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
					&candidate.config.injections) != 0) return -EINVAL;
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

bool integration_test_injection_enabled(integration_test_injection_id_t id) {
	const integration_test_runtime_config_t *config =
		integration_test_runtime_config();
	if(!config || (uint32_t)id >= INTEGRATION_TEST_INJECTION_COUNT) return false;
	for(size_t index = 0; index < config->injections.count; ++index) {
		if(config->injections.items[index] == id) return true;
	}
	return false;
}

bool integration_test_injections_format(
		const integration_test_injection_set_t *injections,
		char *buffer, size_t capacity) {
	if(!buffer || capacity == 0) return false;
	buffer[0] = '\0';
	if(!injections || injections->count > INTEGRATION_TEST_INJECTION_COUNT)
		return false;
	size_t used = 0;
#define APPEND_BYTE(value) do { \
	if(used + 1 >= capacity) { buffer[0] = '\0'; return false; } \
	buffer[used++] = (value); \
} while(0)
	APPEND_BYTE('[');
	for(size_t index = 0; index < injections->count; ++index) {
		integration_test_injection_id_t id = injections->items[index];
		if((uint32_t)id >= INTEGRATION_TEST_INJECTION_COUNT) {
			buffer[0] = '\0';
			return false;
		}
		for(size_t previous = 0; previous < index; ++previous) {
			if(injections->items[previous] == id) {
				buffer[0] = '\0';
				return false;
			}
		}
		if(index != 0) APPEND_BYTE(',');
		const char *name = injection_names[id];
		while(*name) APPEND_BYTE(*name++);
	}
	APPEND_BYTE(']');
	buffer[used] = '\0';
#undef APPEND_BYTE
	return true;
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
