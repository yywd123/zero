#pragma once

#include <stdint.h>

struct stage_hook {
	uint32_t stage;
	uint32_t order;
	const char *name;
	int (*callback)(void *data);
};

#define DEFINE_STAGE_HOOK(hook_name, stage_value, order_value, callback_value) \
	__attribute__((section(".__stage_hook"), used, retain, aligned(8))) \
	static const struct stage_hook __stage_hook_##hook_name = { \
		.stage = (stage_value), \
		.order = (order_value), \
		.name = #hook_name, \
		.callback = (callback_value), \
	}

int stage_hook_run(uint32_t stage, void *data);

#include_next <kernel/stage_hook.h>
