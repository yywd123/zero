#include <pthread.h>
#include <stdint.h>

#include <utils/atomic.h>

#include "test.h"

#define ATOMIC_WORKER_COUNT 4
#define ATOMIC_ITERATIONS 50000

static uint64_t contended_counter;

static void *atomic_increment_worker(void *argument) {
	(void)argument;
	for(size_t i = 0; i < ATOMIC_ITERATIONS; ++i)
		atomic_fetch_add(&contended_counter, 1, ATOMIC_RELAXED);
	return NULL;
}

bool atomic_test(void) {
	uint32_t value = 1;
	TEST_CHECK(atomic_load(&value, ATOMIC_RELAXED) == 1);
	atomic_store(&value, 3, ATOMIC_RELEASE);
	TEST_CHECK(atomic_fetch_add(&value, 2, ATOMIC_ACQ_REL) == 3);
	TEST_CHECK(atomic_add_fetch(&value, 1, ATOMIC_RELAXED) == 6);
	TEST_CHECK(atomic_fetch_or(&value, 8, ATOMIC_RELAXED) == 6);
	TEST_CHECK(atomic_sub_fetch(&value, 4, ATOMIC_ACQ_REL) == 10);

	uint32_t expected = 10;
	while(!atomic_compare_exchange_weak(&value, &expected, 20,
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
		expected = 10;
	TEST_CHECK(value == 20);

	expected = 7;
	TEST_CHECK(!atomic_compare_exchange_weak(&value, &expected, 30,
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE));
	TEST_CHECK(expected == 20 && value == 20);
	expected = 20;
	TEST_CHECK(atomic_compare_exchange_strong(&value, &expected, 30,
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE));
	expected = 20;
	TEST_CHECK(!atomic_compare_exchange_strong(&value, &expected, 40,
		ATOMIC_ACQ_REL, ATOMIC_ACQUIRE));
	TEST_CHECK(expected == 30 && value == 30);

	contended_counter = 0;
	pthread_t workers[ATOMIC_WORKER_COUNT];
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); ++i)
		TEST_CHECK(pthread_create(&workers[i], NULL, atomic_increment_worker,
			NULL) == 0);
	for(size_t i = 0; i < TEST_ARRAY_SIZE(workers); ++i)
		TEST_CHECK(pthread_join(workers[i], NULL) == 0);
	TEST_CHECK(atomic_load(&contended_counter, ATOMIC_RELAXED)
		== ATOMIC_WORKER_COUNT * ATOMIC_ITERATIONS);

	return true;
}
