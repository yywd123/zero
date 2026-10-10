#pragma once

void production_init_bootstrap(void);
#ifdef QEMU_INTEGRATION_TEST
#include <kernel/root_bundle_import.h>
int production_init_integration_launch(root_bundle_launch_source_t *launch, const char **stage);
#endif
