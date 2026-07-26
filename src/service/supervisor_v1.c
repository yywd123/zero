#include <service/registry_v1.h>

void supervisor_v1_init(supervisor_v1_t *supervisor, uint32_t restart_budget,
		uint64_t base_backoff_ns, uint64_t maximum_backoff_ns) {
	if(!supervisor) return;
	*supervisor = (supervisor_v1_t) {
		.restart_budget = restart_budget,
		.base_backoff_ns = base_backoff_ns,
		.maximum_backoff_ns = maximum_backoff_ns,
	};
}

bool supervisor_v1_record_failure(supervisor_v1_t *supervisor,
		uint64_t now_ns, uint64_t *out_restart_ns) {
	if(!supervisor || supervisor->attempts >= supervisor->restart_budget) {
		if(supervisor) supervisor->exhausted = true;
		return false;
	}
	uint64_t delay = supervisor->base_backoff_ns;
	for(uint32_t i = 0; i < supervisor->attempts; i++) {
		if(delay >= supervisor->maximum_backoff_ns
				|| delay > supervisor->maximum_backoff_ns - delay) {
			delay = supervisor->maximum_backoff_ns;
			break;
		}
		delay *= 2;
	}
	if(delay > supervisor->maximum_backoff_ns) delay = supervisor->maximum_backoff_ns;
	supervisor->attempts++;
	if(__builtin_add_overflow(now_ns, delay, &supervisor->next_restart_ns))
		supervisor->next_restart_ns = UINT64_MAX;
	if(out_restart_ns) *out_restart_ns = supervisor->next_restart_ns;
	return true;
}

void supervisor_v1_record_stable(supervisor_v1_t *supervisor) {
	if(!supervisor) return;
	supervisor->attempts = 0;
	supervisor->next_restart_ns = 0;
	supervisor->exhausted = false;
}
