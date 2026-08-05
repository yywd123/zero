#include <kernel/global_state.h>

#include <utils/list.h>

extern list_node_t __global_list_heads_begin[];
extern list_node_t __global_list_heads_end[];

void kernel_global_state_init(void) {
	size_t count = __global_list_heads_end - __global_list_heads_begin;
	for(size_t i = 0; i < count; ++i)
		list_init(&__global_list_heads_begin[i]);
}
