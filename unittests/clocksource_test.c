#include <pthread.h>

#include <kernel/clocksource.h>

#include "test.h"

typedef struct clamp_thread_context {
	uint64_t *last_ns;
	uint64_t candidate_ns;
	uint64_t result_ns;
} clamp_thread_context_t;

static void *clamp_thread(void *opaque) {
	clamp_thread_context_t *context = opaque;
	context->result_ns = clocksource_monotonic_clamp(context->candidate_ns,
		context->last_ns);
	return NULL;
}

bool clocksource_test(void) {
	uint64_t ns;
	TEST_CHECK(clocksource_counter_ns_checked(1000000, 1000, &ns)
		&& ns == 1000);
	TEST_CHECK(clocksource_counter_ns_checked(INT64_MAX, 1000000, &ns)
		&& ns == INT64_MAX);
	TEST_CHECK(clocksource_counter_ns_checked((uint64_t)INT64_MAX + 1,
		1000000, &ns) && ns == (uint64_t)INT64_MAX + 1);
	TEST_CHECK(clocksource_counter_ns_checked(UINT64_MAX - 1, 1000, &ns)
		&& ns == (UINT64_MAX - 1) / 1000);
	TEST_CHECK(!clocksource_counter_ns_checked(UINT64_MAX, UINT64_MAX, &ns));
	TEST_CHECK(!clocksource_counter_ns_checked(1, 1000, NULL));

	uint64_t last_ns = 0;
	uint64_t before_wrap;
	TEST_CHECK(clocksource_counter_ns_checked(UINT64_MAX - 1, 1000,
		&before_wrap));
	TEST_CHECK(clocksource_monotonic_clamp(before_wrap, &last_ns)
		== before_wrap);
	TEST_CHECK(clocksource_monotonic_clamp(0, &last_ns) == before_wrap);
	TEST_CHECK(clocksource_monotonic_clamp(before_wrap, &last_ns)
		== before_wrap);

	enum { THREAD_COUNT = 8 };
	pthread_t threads[THREAD_COUNT];
	clamp_thread_context_t contexts[THREAD_COUNT];
	last_ns = 0;
	for(size_t i = 0; i < THREAD_COUNT; i++) {
		contexts[i] = (clamp_thread_context_t) {
			.last_ns = &last_ns,
			.candidate_ns = (i + 1) * 100,
		};
		TEST_CHECK(pthread_create(&threads[i], NULL, clamp_thread, &contexts[i])
			== 0);
	}
	for(size_t i = 0; i < THREAD_COUNT; i++)
		TEST_CHECK(pthread_join(threads[i], NULL) == 0);
	TEST_CHECK(last_ns == THREAD_COUNT * 100);
	for(size_t i = 0; i < THREAD_COUNT; i++)
		TEST_CHECK(contexts[i].result_ns >= contexts[i].candidate_ns
			&& contexts[i].result_ns <= last_ns);
	return true;
}
