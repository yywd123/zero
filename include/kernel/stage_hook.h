#pragma once

struct stage_hook {
  uint64_t stage;
  void (*callback)(void *data);
};

#define DEFINE_STAGE_HOOK(name, ...) \
	__attribute__((section(".__stage_hook"), used, retain)) \
  struct stage_hook __stage_hook_##name = __VA_ARGS__

void stage_hook_run(uint64_t stage, void *data);

#include_next <kernel/stage_hook.h>