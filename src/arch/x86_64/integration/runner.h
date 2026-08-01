#pragma once

#include <stddef.h>
#include <stdint.h>

#include "integration_test_framework.h"

typedef struct integration_test_runner_config {
	integration_test_environment_t *environment;
	void (*inject_boundary)(void);
	bool (*drain_reclaim)(uint64_t baseline);
	bool (*drain_reclaim_quiescent)(uint64_t baseline);
} integration_test_runner_config_t;

[[noreturn]] void integration_test_runner_run(
	const integration_test_runner_config_t *config);
