#include "runner.h"

#include <kernel/log.h>
#include <kernel/paging.h>
#include <kernel/wait_operation.h>
#include <mm/buddy.h>
#include <kernel/panic.h>
#include <utils/memutils.h>

#include <utils/string.h>

static uint32_t g_rng;

static uint32_t rng_next(void) {
	g_rng = g_rng * 1664525 + 1013904223;
	return g_rng;
}

static void shuffle_tests(const integration_test_case_t **tests, size_t count) {
	for(size_t i = count - 1; i > 0; i--) {
		size_t j = rng_next() % (i + 1);
		if(i != j) {
			const integration_test_case_t *temporary = tests[i];
			tests[i] = tests[j];
			tests[j] = temporary;
		}
	}
}

static uint32_t test_order_hash(const integration_test_case_t *const *tests,
		size_t count) {
	uint32_t hash = 2166136261U;
	for(size_t i = 0; i < count; i++) {
		const char *name = tests[i]->name;
		while(*name) {
			hash ^= (uint8_t)*name++;
			hash *= 16777619U;
		}
	}
	return hash;
}

static size_t flatten_profile(const integration_test_profile_t *profile,
		const integration_test_case_t **queue, size_t capacity) {
	if(profile->ordered_test_count != 0) {
		if(!profile->ordered_test_names
				|| profile->ordered_test_count > capacity)
			panic("test: invalid ordered profile");
		for(size_t order = 0; order < profile->ordered_test_count; order++) {
			const integration_test_case_t *match = NULL;
			for(size_t suite_index = 0; suite_index < profile->suite_count;
					suite_index++) {
				const integration_test_suite_t *suite
					= profile->suites[suite_index];
				for(size_t test_index = 0; test_index < suite->test_count;
						test_index++) {
					const integration_test_case_t *test
						= &suite->tests[test_index];
					if(strcmp(test->name, profile->ordered_test_names[order]) != 0)
						continue;
					if(match) panic("test: duplicate ordered test name");
					match = test;
				}
			}
			if(!match) panic("test: ordered profile test unavailable");
			queue[order] = match;
		}
		return profile->ordered_test_count;
	}
	size_t count = 0;
	for(size_t suite_index = 0; suite_index < profile->suite_count;
			suite_index++) {
		const integration_test_suite_t *suite = profile->suites[suite_index];
		if(!suite || !suite->tests) panic("test: invalid suite");
		for(size_t test_index = 0; test_index < suite->test_count; test_index++) {
			if(count == capacity) panic("test: too many tests for queue");
			queue[count++] = &suite->tests[test_index];
		}
	}
	return count;
}

[[noreturn]] void integration_test_runner_run(
		const integration_test_runner_config_t *config) {
	integration_test_environment_t *environment = config->environment;
	const integration_test_profile_t *profile = environment->profile;
	const integration_test_case_t *base_queue[64];
	size_t test_count = flatten_profile(profile, base_queue,
		sizeof(base_queue) / sizeof(base_queue[0]));
	uint64_t start_pages = buddy_allocated_pages();
	char injections[INTEGRATION_TEST_INJECTION_FORMAT_MAX];
	if(!integration_test_injections_format(&environment->injections,
			injections, sizeof(injections)))
		panic("test: failed to format injections");
	printk("test: running %u iterations (start=%lu pages, %zu tests, cpus=%u "
		"seed=%u inject=%s)\n", environment->iterations, start_pages,
		test_count, environment->online_cpus, environment->seed,
		injections);

	uint32_t total_failures = 0;
	uint32_t total_executed = 0;
	uint32_t total_skipped = 0;
	const integration_test_case_t *queue[64];

	g_rng = environment->seed;
	for(uint32_t iteration = 0; iteration < environment->iterations; iteration++) {
		uint64_t iteration_baseline = buddy_allocated_pages();
		for(size_t i = 0; i < test_count; i++) queue[i] = base_queue[i];
		shuffle_tests(queue, test_count);
		atomic_store(&environment->progress.current_iteration, iteration,
			ATOMIC_RELEASE);
		atomic_store(&environment->progress.current_order_hash,
			test_order_hash(queue, test_count), ATOMIC_RELEASE);
		for(size_t i = 0; i < test_count; i++) {
			const integration_test_case_t *test = queue[i];
			if(environment->online_cpus < test->min_cpus) {
				total_skipped++;
				printk("  [SKIP] iter=%u test=%s min_cpus=%u online_cpus=%u\n",
					iteration, test->name, test->min_cpus,
					environment->online_cpus);
				continue;
			}
			total_executed++;
			atomic_store(&environment->progress.current_test_index, i,
				ATOMIC_RELEASE);
			environment->progress.current_test_name = test->name;
			config->inject_boundary();
			uint64_t test_baseline = buddy_allocated_pages();
			int64_t result = test->run();
			bool reclaimed = config->drain_reclaim(test_baseline);
			if(result == 0 && !reclaimed) result = -ENOMEM;
			if(result != 0) {
				total_failures++;
				printk("  [FAIL] iter=%u test=%s result=%ld seed=%u inject=%s\n",
					iteration, test->name, result, environment->seed,
					injections);
				printk("test: complete iterations=%u executed=%u skipped=%u failures=%u "
					"pages=%lu/%lu cooperative_tlb=%lu seed=%u inject=%s FAIL\n",
					environment->iterations, total_executed, total_skipped,
					total_failures, buddy_allocated_pages(), start_pages,
					paging_test_cooperative_services(), environment->seed,
					injections);
				integration_test_environment_finish(false);
			}
		}
		environment->progress.current_test_name = NULL;

		(void)config->drain_reclaim_quiescent(iteration_baseline);
		uint64_t iteration_final = buddy_allocated_pages();
		if(iteration_final != iteration_baseline)
			printk("  [WARN] iteration %u leaked %ld pages\n", iteration,
				(int64_t)(iteration_final - iteration_baseline));

		printk("iteration %u/%u (failures=%u)\n", iteration + 1,
			environment->iterations, total_failures);
	}

	uint64_t final_pages = buddy_allocated_pages();
	uint64_t cooperative_tlb = paging_test_cooperative_services();
	bool passed = total_failures == 0 && final_pages == start_pages
		&& wait_operation_pending() == 0;
	if(profile->final_pass) passed = profile->final_pass() && passed;

	printk("test: complete iterations=%u executed=%u skipped=%u failures=%u "
		"pages=%lu/%lu cooperative_tlb=%lu seed=%u inject=%s %s\n",
		environment->iterations, total_executed, total_skipped, total_failures,
		final_pages, start_pages, cooperative_tlb, environment->seed,
		injections, passed ? "PASS" : "FAIL");

	integration_test_environment_finish(passed);
}
