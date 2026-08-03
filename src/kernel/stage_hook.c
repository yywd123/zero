#include <kernel/stage_hook.h>

#include <utils/debug.h>
#include <utils/string.h>

extern const struct stage_hook __stage_hooks_begin[];
extern const struct stage_hook __stage_hooks_end[];

typedef enum {
	STAGE_STATE_PENDING,
	STAGE_STATE_RUNNING,
	STAGE_STATE_COMPLETE,
	STAGE_STATE_FAILED,
} stage_state_t;

static stage_state_t stage_states[STAGE_HOOK_COUNT];

int stage_hook_run(uint32_t stage, void *data) {
	if(stage >= STAGE_HOOK_COUNT) return -EINVAL;
	if(stage_states[stage] == STAGE_STATE_RUNNING)
		panic("stage_hook: recursive run stage=%u", stage);
	if(stage_states[stage] == STAGE_STATE_COMPLETE
			|| stage_states[stage] == STAGE_STATE_FAILED)
		return -EALREADY;

	size_t nr = __stage_hooks_end - __stage_hooks_begin;
	size_t matching = 0;
	for(size_t i = 0; i < nr; i++) {
		const struct stage_hook *hook = &__stage_hooks_begin[i];
		if(hook->stage >= STAGE_HOOK_COUNT)
			panic("stage_hook: invalid stage index=%lu stage=%u", i,
				hook->stage);
		if(hook->stage != stage) continue;
		if(!hook->name || !hook->callback)
			panic("stage_hook: invalid descriptor index=%lu", i);
		matching++;
		for(size_t j = i + 1; j < nr; j++) {
			const struct stage_hook *other = &__stage_hooks_begin[j];
			if(other->stage != stage) continue;
			if(hook->order == other->order)
				panic("stage_hook: duplicate order stage=%u order=%u hooks=%s/%s",
					stage, hook->order, hook->name,
					other->name ? other->name : "<unnamed>");
			if(other->name && strcmp(hook->name, other->name) == 0)
				panic("stage_hook: duplicate name stage=%u hook=%s",
					stage, hook->name);
		}
	}

	debug_msg("stage_hook: running stage=%u matching=%lu total=%lu\n",
		stage, matching, nr);
	stage_states[stage] = STAGE_STATE_RUNNING;
	uint32_t previous_order = 0;
	bool have_previous = false;
	for(size_t executed = 0; executed < matching; executed++) {
		const struct stage_hook *selected = NULL;
		for(size_t i = 0; i < nr; i++) {
			const struct stage_hook *hook = &__stage_hooks_begin[i];
			if(hook->stage != stage
					|| (have_previous && hook->order <= previous_order))
				continue;
			if(!selected || hook->order < selected->order) selected = hook;
		}
		if(!selected) panic("stage_hook: ordering gap stage=%u", stage);
		debug_msg("stage_hook: run stage=%u order=%u hook=%s\n",
			stage, selected->order, selected->name);
		int ret = selected->callback(data);
		if(ret != 0) {
			stage_states[stage] = STAGE_STATE_FAILED;
			debug_msg("stage_hook: failed stage=%u order=%u hook=%s ret=%d\n",
				stage, selected->order, selected->name, ret);
			return ret;
		}
		previous_order = selected->order;
		have_previous = true;
	}
	stage_states[stage] = STAGE_STATE_COMPLETE;
	return 0;
}
