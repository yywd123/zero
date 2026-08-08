#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zero/abi.h>

struct process;
struct thread;
struct memory_object;

struct thread *integration_test_platform_create_guest_process(
	const void *image, size_t image_size, struct process **process_out);
int64_t integration_test_platform_wait_process_death(struct process *process);
struct thread *integration_test_platform_create_guest_process_full(
	const void *image, size_t image_size, struct process **process_out,
	bool install_self_caps, struct memory_object **code_out, bool needs_domain);
struct thread *integration_test_platform_create_additional_thread(
	struct process *process, uintptr_t stack_base);
struct memory_object *integration_test_platform_map_control_page(
	struct process *process, volatile uint64_t **out_words);
int64_t integration_test_platform_run_guest(const void *image,
	size_t image_size, int64_t expected_exit);
int64_t integration_test_platform_run_supervised_smoke(const void *payload,
	size_t payload_length);
bool integration_test_platform_drain_reclaim(uint64_t baseline);
bool integration_test_platform_drain_reclaim_quiescent(uint64_t baseline);

#define INTEGRATION_TEST_CODE_VADDR UINT64_C(0x0000000000400000)
#define INTEGRATION_TEST_REMAP_PROBE_VADDR UINT64_C(0x0000000000600000)
#define INTEGRATION_TEST_REMAP_RESULT_VADDR UINT64_C(0x0000000000610000)
#define INTEGRATION_TEST_STACK_PAGES 4
#define INTEGRATION_TEST_STACK_BASE \
	(ZERO_USER_VADDR_MAX - INTEGRATION_TEST_STACK_PAGES * UINT64_C(0x1000))
#define INTEGRATION_TEST_STACK_ALIGNMENT 16
#define INTEGRATION_TEST_WATCHDOG_TIMEOUT UINT64_C(5000000000)
#define INTEGRATION_TEST_REAPER_BUDGET 8
