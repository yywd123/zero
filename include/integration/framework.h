#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <integration/manifest.h>

typedef struct integration_test_case {
	const char *name;
	int64_t (*run)(void);
	uint32_t min_cpus;
} integration_test_case_t;

typedef struct integration_test_suite {
	const char *name;
	const integration_test_case_t *tests;
	size_t test_count;
} integration_test_suite_t;

typedef struct integration_test_profile {
	const char *name;
	const integration_test_suite_t *const *suites;
	size_t suite_count;
	const char *const *ordered_test_names;
	size_t ordered_test_count;
	bool (*final_pass)(void);
} integration_test_profile_t;

typedef struct integration_test_backend {
	const char *name;
	void (*finish)(bool passed);
	void (*panic_exit)(uintptr_t transport_status);
} integration_test_backend_t;

typedef struct integration_test_progress {
	volatile uint32_t current_iteration;
	volatile uint32_t current_test_index;
	volatile uint32_t current_order_hash;
	const char *volatile current_test_name;
} integration_test_progress_t;

typedef struct integration_test_environment {
	const integration_test_backend_t *backend;
	const integration_test_profile_t *profile;
	integration_test_progress_t progress;
	uint32_t iterations;
	uint32_t seed;
	integration_test_injection_set_t injections;
	uint32_t online_cpus;
} integration_test_environment_t;

void integration_test_environment_install(
	integration_test_environment_t *environment);
integration_test_environment_t *integration_test_environment_current(void);
[[noreturn]] void integration_test_environment_finish(bool passed);
[[noreturn]] void integration_test_environment_panic_exit(void);
