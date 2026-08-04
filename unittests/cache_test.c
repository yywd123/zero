#include <kernel/cache.h>
#include <kernel/io.h>

#include <utils/memutils.h>

#include "test.h"

typedef struct cache_event_record {
	x86_cache_test_event_t event;
	x86_cache_writeback_method_t method;
	uintptr_t data;
} cache_event_record_t;

static cache_event_record_t events[16];
static size_t event_count;

static void record_event(x86_cache_test_event_t event,
		x86_cache_writeback_method_t method, uintptr_t data) {
	if(event_count < TEST_ARRAY_SIZE(events))
		events[event_count++] = (cache_event_record_t) {
			.event = event,
			.method = method,
			.data = data,
		};
}

bool cache_test(void) {
	x86_cache_cpuid_snapshot_t snapshot = {
		.max_basic_leaf = CPUID_LEAF_EXTENDED_FEATURES,
		.leaf1_ebx = 8U << 8,
		.leaf1_edx = CPUID_FEATURE_CLFLUSH,
		.leaf7_ebx = CPUID_EXTENDED_FEATURE_CLFLUSHOPT
			| CPUID_EXTENDED_FEATURE_CLWB,
	};
	x86_cache_config_t config;
	TEST_CHECK(x86_cache_config_from_cpuid(&snapshot, &config) == 0
		&& config.line_size == 64
		&& config.writeback_method == X86_CACHE_WRITEBACK_CLWB);
	snapshot.leaf7_ebx = CPUID_EXTENDED_FEATURE_CLFLUSHOPT;
	TEST_CHECK(x86_cache_config_from_cpuid(&snapshot, &config) == 0
		&& config.writeback_method == X86_CACHE_WRITEBACK_CLFLUSHOPT);
	snapshot.max_basic_leaf = 1;
	TEST_CHECK(x86_cache_config_from_cpuid(&snapshot, &config) == 0
		&& config.writeback_method == X86_CACHE_WRITEBACK_CLFLUSH);
	snapshot.leaf1_edx = 0;
	TEST_CHECK(x86_cache_config_from_cpuid(&snapshot, &config) == -ENOTSUP);
	snapshot.leaf1_edx = CPUID_FEATURE_CLFLUSH;
	snapshot.leaf1_ebx = 0;
	TEST_CHECK(x86_cache_config_from_cpuid(&snapshot, &config) == -EINVAL);

	const x86_cache_test_backend_t backend = {.event = record_event};
	x86_cache_set_test_backend(&backend);
	x86_cache_set_test_config(&(x86_cache_config_t) {
		.line_size = 64,
		.writeback_method = X86_CACHE_WRITEBACK_CLWB,
	});
	event_count = 0;
	TEST_CHECK(x86_cache_writeback_range((void *)0x103f, 2) == 0);
	TEST_CHECK(event_count == 4
		&& events[0].event == X86_CACHE_TEST_PRE_FENCE
		&& events[1].event == X86_CACHE_TEST_WRITEBACK_LINE
		&& events[1].method == X86_CACHE_WRITEBACK_CLWB
		&& events[1].data == 0x1000
		&& events[2].event == X86_CACHE_TEST_WRITEBACK_LINE
		&& events[2].data == 0x1040
		&& events[3].event == X86_CACHE_TEST_POST_FENCE);
	event_count = 0;
	TEST_CHECK(x86_cache_writeback_range(NULL, 0) == 0 && event_count == 0);
	TEST_CHECK(x86_cache_writeback_range(NULL, 1) == -EINVAL);
	TEST_CHECK(x86_cache_writeback_range((void *)(UINTPTR_MAX - 1), 3)
		== -EOVERFLOW);
	x86_cache_set_test_config(NULL);
	TEST_CHECK(x86_cache_writeback_range((void *)0x1000, 1) == -ENOTSUP);
	x86_cache_set_test_backend(NULL);
	return true;
}
