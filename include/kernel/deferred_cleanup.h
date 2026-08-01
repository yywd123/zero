#pragma once

#include <stddef.h>

/* Run each deferred-cleanup domain with the stated per-domain budget. */
void kernel_reap_deferred(size_t per_domain_budget);
