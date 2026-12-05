#include <string.h>

#include <kernel/cpu.h>
#include <kernel/terminal_dump.h>

#include "test.h"

/*
 * AP 启动覆盖与 stop_status 的分档。这两个判据决定 dump 能不能声称
 * “每个目标 CPU 都确认停止”，所以红证人不是可选项：
 *   - 覆盖未知（启动循环没跑完 / 还有 CPU 既没 READY 也没被记为不可用）→ unknown
 *   - 覆盖已知但 stop 有缺口 → incomplete
 *   - 两者都满足 → complete
 */

static bool test_coverage_requires_complete_attempts(void) {
	cpu_start_coverage_t coverage = {
		.started = 3, .skipped_unusable = 0, .pending = 0,
		.attempts_complete = false,
	};
	TEST_CHECK(!cpu_start_coverage_known(&coverage));
	coverage.attempts_complete = true;
	TEST_CHECK(cpu_start_coverage_known(&coverage));
	return true;
}

static bool test_coverage_rejects_pending_cpu(void) {
	cpu_start_coverage_t coverage = {
		.started = 2, .skipped_unusable = 1, .pending = 1,
		.attempts_complete = true,
	};
	TEST_CHECK(!cpu_start_coverage_known(&coverage));
	coverage.pending = 0;
	TEST_CHECK(cpu_start_coverage_known(&coverage));
	TEST_CHECK(!cpu_start_coverage_known(NULL));
	return true;
}

static bool test_stop_status_unknown_without_coverage(void) {
	apic_fatal_stop_result_t stop = {
		.stop_available = true, .delivery_failed = 0,
		.targets = 3, .acknowledgements = 3,
	};
	TEST_CHECK(strcmp(x86_terminal_stop_status(false, &stop), "unknown") == 0);
	TEST_CHECK(strcmp(x86_terminal_stop_status(true, NULL), "unknown") == 0);
	return true;
}

static bool test_stop_status_incomplete_on_gap(void) {
	apic_fatal_stop_result_t stop = {
		.stop_available = true, .delivery_failed = 0,
		.targets = 3, .acknowledgements = 2,
	};
	TEST_CHECK(strcmp(x86_terminal_stop_status(true, &stop), "incomplete") == 0);
	stop.acknowledgements = 3;
	stop.delivery_failed = 1;
	TEST_CHECK(strcmp(x86_terminal_stop_status(true, &stop), "incomplete") == 0);
	stop.delivery_failed = 0;
	stop.stop_available = false;
	TEST_CHECK(strcmp(x86_terminal_stop_status(true, &stop), "incomplete") == 0);
	return true;
}

static bool test_stop_status_complete(void) {
	apic_fatal_stop_result_t stop = {
		.stop_available = true, .delivery_failed = 0,
		.targets = 3, .acknowledgements = 3,
	};
	TEST_CHECK(strcmp(x86_terminal_stop_status(true, &stop), "complete") == 0);
	return true;
}

bool cpu_start_coverage_test(void) {
	TEST_CHECK(test_coverage_requires_complete_attempts());
	TEST_CHECK(test_coverage_rejects_pending_cpu());
	TEST_CHECK(test_stop_status_unknown_without_coverage());
	TEST_CHECK(test_stop_status_incomplete_on_gap());
	TEST_CHECK(test_stop_status_complete());
	return true;
}
