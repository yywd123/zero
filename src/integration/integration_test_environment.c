#include "integration_test_framework.h"

#include <utils/debug.h>

static integration_test_environment_t *current_environment;

void integration_test_environment_install(
		integration_test_environment_t *environment) {
	if(!environment || !environment->backend || !environment->profile
			|| current_environment)
		panic("test: invalid integration environment installation");
	current_environment = environment;
}

integration_test_environment_t *integration_test_environment_current(void) {
	if(!current_environment) panic("test: integration environment unavailable");
	return current_environment;
}

[[noreturn]] void integration_test_environment_finish(bool passed) {
	integration_test_environment_t *environment
		= integration_test_environment_current();
	environment->backend->finish(passed);
	panic("test: integration backend finish returned");
}

[[noreturn]] void integration_test_environment_panic_exit(void) {
	integration_test_environment_t *environment
		= integration_test_environment_current();
	environment->backend->panic_exit();
	panic("test: integration backend panic exit returned");
}
