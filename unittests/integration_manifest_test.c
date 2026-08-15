#include <integration/manifest.h>

#include <string.h>

#include "test.h"

static const char valid_manifest[] =
	"profile=active\n"
	"iterations=2\n"
	"seed=7\n"
	"inject=[]\n"
	"terminal_policy=exit\n"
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
		&& config->injections.count == 0
		&& config->profile_id == INTEGRATION_TEST_PROFILE_ACTIVE
		&& config->terminal_policy == INTEGRATION_TEST_TERMINAL_EXIT);
	char formatted[INTEGRATION_TEST_INJECTION_FORMAT_MAX];
	TEST_CHECK(integration_test_injections_format(&config->injections,
		formatted, sizeof(formatted)) && strcmp(formatted, "[]") == 0);
	TEST_CHECK(integration_test_runtime_payload(&payload_length) == payload
		&& payload_length == sizeof(payload));
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EALREADY);

	static const char injected_manifest[] =
		"profile=active\niterations=1\nseed=9\n"
		"inject=[boundary,sched-commit,fatal-uart-busy]\n"
		"terminal_policy=hang-on-fault\n"
		"payload_id=ring3-smoke-flat-v1\npayload_size=3\n"
		"payload_sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";
	integration_test_manifest_test_reset();
	backend = manifest_backend(injected_manifest, sizeof(injected_manifest) - 1,
		payload, sizeof(payload));
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == 0);
	config = integration_test_runtime_config();
	TEST_CHECK(config && config->injections.count == 3
		&& config->injections.items[0] == INTEGRATION_TEST_INJECTION_BOUNDARY
		&& config->injections.items[1] == INTEGRATION_TEST_INJECTION_SCHED_COMMIT
		&& config->injections.items[2]
			== INTEGRATION_TEST_INJECTION_FATAL_UART_BUSY
		&& config->terminal_policy == INTEGRATION_TEST_TERMINAL_HANG_ON_FAULT);
	TEST_CHECK(integration_test_injection_enabled(
		INTEGRATION_TEST_INJECTION_BOUNDARY));
	TEST_CHECK(!integration_test_injection_enabled(
		INTEGRATION_TEST_INJECTION_FATAL_STOP));
	TEST_CHECK(integration_test_injections_format(&config->injections,
		formatted, sizeof(formatted))
		&& strcmp(formatted, "[boundary,sched-commit,fatal-uart-busy]") == 0);
	char too_small[4] = "bad";
	TEST_CHECK(!integration_test_injections_format(&config->injections,
		too_small, sizeof(too_small)) && too_small[0] == '\0');
	char exact[sizeof("[boundary,sched-commit,fatal-uart-busy]")];
	TEST_CHECK(integration_test_injections_format(&config->injections,
		exact, sizeof(exact))
		&& strcmp(exact, "[boundary,sched-commit,fatal-uart-busy]") == 0);
	char one_short[sizeof(exact) - 1] = "bad";
	TEST_CHECK(!integration_test_injections_format(&config->injections,
		one_short, sizeof(one_short)) && one_short[0] == '\0');
	TEST_CHECK(!integration_test_injections_format(&config->injections,
		formatted, 0));
	integration_test_injection_set_t invalid_set = {
		.items = { INTEGRATION_TEST_INJECTION_BOUNDARY,
			INTEGRATION_TEST_INJECTION_BOUNDARY },
		.count = 2,
	};
	TEST_CHECK(!integration_test_injections_format(&invalid_set,
		formatted, sizeof(formatted)) && formatted[0] == '\0');
	invalid_set.items[1] = INTEGRATION_TEST_INJECTION_COUNT;
	TEST_CHECK(!integration_test_injections_format(&invalid_set,
		formatted, sizeof(formatted)) && formatted[0] == '\0');
	TEST_CHECK(!integration_test_injections_format(NULL,
		formatted, sizeof(formatted)));
	TEST_CHECK(!integration_test_injections_format(&config->injections, NULL, 0));

	static const char all_injections_manifest[] =
		"profile=active\niterations=1\nseed=1\n"
		"inject=[boundary,sched-prepare,sched-commit,ap-partial-start-fatal,"
		"fatal-owner-nmi,fatal-uart-busy,fatal-stop]\n"
		"terminal_policy=exit\npayload_id=ring3-smoke-flat-v1\npayload_size=3\n"
		"payload_sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";
	integration_test_manifest_test_reset();
	backend = manifest_backend(all_injections_manifest,
		sizeof(all_injections_manifest) - 1, payload, sizeof(payload));
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == 0);
	config = integration_test_runtime_config();
	TEST_CHECK(config && config->injections.count == INTEGRATION_TEST_INJECTION_COUNT
		&& integration_test_injections_format(&config->injections,
			formatted, sizeof(formatted))
		&& strcmp(formatted,
			"[boundary,sched-prepare,sched-commit,ap-partial-start-fatal,"
			"fatal-owner-nmi,fatal-uart-busy,fatal-stop]") == 0);

	static const char duplicate_injection_manifest[] =
		"profile=active\niterations=1\nseed=1\ninject=[boundary,boundary]\n"
		"terminal_policy=exit\npayload_id=ring3-smoke-flat-v1\npayload_size=3\n"
		"payload_sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";
	integration_test_manifest_test_reset();
	backend = manifest_backend(duplicate_injection_manifest,
		sizeof(duplicate_injection_manifest) - 1, payload, sizeof(payload));
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EINVAL);

	static const char spaced_injection_manifest[] =
		"profile=active\niterations=1\nseed=1\ninject= [boundary]\n"
		"terminal_policy=exit\npayload_id=ring3-smoke-flat-v1\npayload_size=3\n"
		"payload_sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";
	integration_test_manifest_test_reset();
	backend = manifest_backend(spaced_injection_manifest,
		sizeof(spaced_injection_manifest) - 1, payload, sizeof(payload));
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EINVAL);

	static const char trailing_injection_manifest[] =
		"profile=active\niterations=1\nseed=1\ninject=[boundary,]\n"
		"terminal_policy=exit\npayload_id=ring3-smoke-flat-v1\npayload_size=3\n"
		"payload_sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";
	integration_test_manifest_test_reset();
	backend = manifest_backend(trailing_injection_manifest,
		sizeof(trailing_injection_manifest) - 1, payload, sizeof(payload));
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EINVAL);

	static const char phase4_injection_manifest[] =
		"profile=active\niterations=1\nseed=1\n"
		"inject=[phase4-thread-stack]\nterminal_policy=exit\n"
		"payload_id=ring3-smoke-flat-v1\npayload_size=3\n"
		"payload_sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";
	integration_test_manifest_test_reset();
	backend = manifest_backend(phase4_injection_manifest,
		sizeof(phase4_injection_manifest) - 1, payload, sizeof(payload));
	integration_test_manifest_set_test_backend(&backend);
	TEST_CHECK(integration_test_manifest_import_boot_payload() == -EINVAL);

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
