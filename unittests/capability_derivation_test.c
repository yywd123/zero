#include <string.h>

#include <kernel/capability.h>

#include "test.h"

/* capability 的 host 测试 backend 定义在 capability_batch_test.c，
 * call_completion_test.c 也以同样方式引用。 */
extern void *capability_host_allocate(size_t size);
extern void capability_host_free(void *allocation);
extern void capability_host_lock(void);
extern void capability_host_unlock(void);

/*
 * capability_derive 的深度上限。
 *
 * derivation tree 的 root node depth 为 0，每层 derive 让 depth 加一。达到
 * CAP_DERIVATION_MAX_DEPTH 之后再深一层必须返回 -EDEPTH，而不是静默接受。
 * 这是 EDEPTH 的语义：派生或嵌套深度达到实现推进上限。
 */

typedef struct derivation_slice {
	kobject_t object;
} derivation_slice_t;

static void derivation_slice_release(kobject_t *base) {
	(void)base;
}

bool capability_derivation_test(void) {
	capability_set_test_backend(&(capability_test_backend_t) {
		.allocate = capability_host_allocate,
		.free = capability_host_free,
		.lock = capability_host_lock,
		.unlock = capability_host_unlock,
	});

	/* derive 要求 source 同时带 DUPLICATE 权限和 DELEGATABLE 标记，
	 * 且每层都只能用不超过 source 的 rights/flags，所以各层取同一组。 */
	const uint64_t rights = CAP_RIGHT_DUPLICATE | CAP_RIGHT_MEMORY_MAP;
	const uint32_t flags = CAP_ENTRY_DELEGATABLE;

	static capability_table_t tables[CAP_DERIVATION_MAX_DEPTH + 2];
	static cap_handle_t handles[CAP_DERIVATION_MAX_DEPTH + 2];
	static derivation_slice_t slice;

	memset(&slice, 0, sizeof(slice));
	kobject_init(&slice.object, KOBJECT_TYPE_MEMORY_SLICE,
		derivation_slice_release);

	capability_table_init(&tables[0], 1);
	TEST_CHECK(capability_install(&tables[0], &slice.object, rights, flags,
		&handles[0]) == 0);

	/* derive 要求 source_table != target_table，因此每层用一个独立 table。 */
	for(uint32_t depth = 1; depth <= CAP_DERIVATION_MAX_DEPTH; depth++) {
		capability_table_init(&tables[depth], 1);
		TEST_CHECK(capability_derive(&tables[depth - 1], handles[depth - 1],
			&tables[depth], rights, flags, &handles[depth]) == 0);
	}

	capability_table_init(&tables[CAP_DERIVATION_MAX_DEPTH + 1], 1);
	TEST_CHECK(capability_derive(&tables[CAP_DERIVATION_MAX_DEPTH],
		handles[CAP_DERIVATION_MAX_DEPTH],
		&tables[CAP_DERIVATION_MAX_DEPTH + 1], rights, flags,
		&handles[CAP_DERIVATION_MAX_DEPTH + 1]) == -EDEPTH);

	for(uint32_t i = 0; i <= CAP_DERIVATION_MAX_DEPTH + 1; i++)
		capability_table_destroy(&tables[i]);

	return true;
}
