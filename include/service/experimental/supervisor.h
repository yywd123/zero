#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Package-internal Spawn/Registry composition API; not independently versioned. */

typedef struct supervisor {
	uint32_t restart_budget;
	uint32_t attempts;
	uint64_t base_backoff_ns;
	uint64_t maximum_backoff_ns;
	uint64_t next_restart_ns;
	bool exhausted;
} supervisor_t;

void supervisor_init(supervisor_t *supervisor, uint32_t restart_budget,
	uint64_t base_backoff_ns, uint64_t maximum_backoff_ns);
bool supervisor_record_failure(supervisor_t *supervisor,
	uint64_t now_ns, uint64_t *out_restart_ns);
void supervisor_record_stable(supervisor_t *supervisor);
