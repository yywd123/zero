#pragma once

typedef struct stack_frame_t {
	struct stack_frame_t *bp;
	uintptr_t ip;
} stack_frame_t;

static inline uintptr_t stack_frame_return_address(uint32_t level) {
	stack_frame_t *frame = NULL;
	asm volatile("mov %%rbp, %0" : "=r"(frame));

	for(uint32_t i = 0; i < level && frame != NULL; i++) frame = frame->bp;

	return frame ? frame->ip : 0;
}
