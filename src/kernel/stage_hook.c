#include <kernel/stage_hook.h>

#include <utils/debug.h>
#include <utils/string.h>

extern struct stage_hook __stage_hooks_begin[];
extern struct stage_hook __stage_hooks_end[];

void stage_hook_run(uint64_t stage, void *data) {
  size_t nr = __stage_hooks_end - __stage_hooks_begin;

  debug_msg("stage_hook_run: running stage %ld, total_hooks=%ld\n", stage, nr);

  for (size_t i = 0; i < nr; ++i) {
    struct stage_hook *hook = &__stage_hooks_begin[i];

    if (hook->stage != stage) continue;
    if (!hook->callback) {
      panic("null stage_hook callback hooks[%ld]", i);
    }
    
    hook->callback(data);
  }
}
