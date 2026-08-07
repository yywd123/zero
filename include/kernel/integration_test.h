#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
	INTEGRATION_HOOK_EVENT_INJECT,
	INTEGRATION_HOOK_EVENT_SCHED_COMMITTED,
	INTEGRATION_HOOK_EVENT_ADDRESS_SPACE_LAST_RELEASE,
	INTEGRATION_HOOK_EVENT_WAIT_CALLBACK,
	INTEGRATION_HOOK_EVENT_INTERRUPT_POST_EOI,
	INTEGRATION_HOOK_EVENT_PANIC_EXIT,
} integration_hook_event_t;

typedef enum {
	INTEGRATION_HOOK_QUERY_SYSCALL_OVERRIDE,
	INTEGRATION_HOOK_QUERY_THREAD_CREATE_FAULT,
	INTEGRATION_HOOK_QUERY_FAULT_ENABLED,
} integration_hook_query_t;

typedef enum {
	INTEGRATION_HOOK_WAIT_PROCESS,
	INTEGRATION_HOOK_WAIT_CAPABILITY_DEPENDENCY,
} integration_hook_wait_kind_t;

#ifdef QEMU_INTEGRATION_TEST
typedef struct integration_test_runtime_config integration_test_runtime_config_t;

#define TEST_INJECT_BOUNDARY BIT(0)
#define TEST_INJECT_SCHED_PREPARE BIT(1)
#define TEST_INJECT_SCHED_COMMIT BIT(2)
#define TEST_INJECT_AHCI_CMD_TABLE_ALLOC BIT(3)
#define TEST_INJECT_AHCI_IDENTIFY_ALLOC BIT(4)
#define TEST_INJECT_AHCI_POST_SUBMIT_TIMEOUT BIT(5)
#define TEST_INJECT_AP_PARTIAL_START_FATAL BIT(7)
#define TEST_INJECT_AHCI_SKIP_QUIESCE_FAILURE BIT(8)

#define TEST_THREAD_CREATE_FAULT_KERNEL_STACK 1U
#define TEST_THREAD_CREATE_FAULT_PROCESS_DYING 2U

#define PHASE4_FAULT_RESOURCE_CHILD_QUOTA BIT(0)
#define PHASE4_FAULT_RESOURCE_PROCESS_QUOTA BIT(1)
#define PHASE4_FAULT_THREAD_STACK BIT(2)
#define PHASE4_FAULT_THREAD_REVALIDATE BIT(3)
#define PHASE4_FAULT_THREAD_CAP_INSTALL BIT(4)
#define PHASE4_FAULT_ENDPOINT_DOMAIN BIT(5)
#define PHASE4_FAULT_ENDPOINT_OWNER_BIND BIT(6)
#define PHASE4_FAULT_ENDPOINT_CAP_INSTALL BIT(7)
#define PHASE4_FAULT_WAIT_TARGET_DEATH BIT(8)
#define PHASE4_FAULT_WAIT_REVOKE BIT(9)
#define PHASE4_FAULT_EXPECTED ((1U << 10) - 1)

#define TEST_ENDPOINT_FAULT_DOMAIN 1U
#define TEST_ENDPOINT_FAULT_OWNER_BIND 2U
#define TEST_ENDPOINT_FAULT_CAP_INSTALL 3U

struct intr_regs_frame;
struct process;

void integration_hook_emit(integration_hook_event_t event,
	uintptr_t argument0, uintptr_t argument1);
uintptr_t integration_hook_query(integration_hook_query_t query,
	uintptr_t argument0, uintptr_t argument1);

[[noreturn]] void integration_test_run(void);
int integration_test_manifest_import_boot_payload(void);
const integration_test_runtime_config_t *integration_test_runtime_config(void);
bool integration_test_injection_enabled(uint32_t mask);
void integration_test_inject(uint32_t point);
void qemu_test_synthetic_accept_hook(struct process *process,
	uint64_t proposal_handle, bool consumed);
void qemu_test_thread_create_fault_arm(uint32_t point);
void qemu_test_phase4_fault_hit(uint32_t point);
uint32_t qemu_test_phase4_fault_hits(void);
#endif

#ifdef QEMU_INTEGRATION_TEST
#define INTEGRATION_HOOK_EMIT(event, argument0, argument1) \
	integration_hook_emit((event), (uintptr_t)(argument0), \
		(uintptr_t)(argument1))
#define INTEGRATION_HOOK_QUERY(query, argument0, argument1) \
	integration_hook_query((query), (uintptr_t)(argument0), \
		(uintptr_t)(argument1))
#else
/* Disabled hooks do not evaluate arguments or retain dispatcher references. */
#define INTEGRATION_HOOK_EMIT(event, argument0, argument1) ((void)0)
#define INTEGRATION_HOOK_QUERY(query, argument0, argument1) ((uintptr_t)0)
#endif

#define INTEGRATION_HOOK_INJECT(point) \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_INJECT, (point), 0)
#define INTEGRATION_HOOK_SCHED_COMMITTED() \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_SCHED_COMMITTED, 0, 0)
#define INTEGRATION_HOOK_ADDRESS_SPACE_LAST_RELEASE() \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_ADDRESS_SPACE_LAST_RELEASE, 0, 0)
#define INTEGRATION_HOOK_WAIT_CALLBACK(kind) \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_WAIT_CALLBACK, (kind), 0)
#define INTEGRATION_HOOK_INTERRUPT_POST_EOI(vector) \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_INTERRUPT_POST_EOI, (vector), 0)
#define INTEGRATION_HOOK_PANIC_EXIT() \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_PANIC_EXIT, 0, 0)

#define INTEGRATION_HOOK_SYSCALL_OVERRIDE(frame) \
	((bool)INTEGRATION_HOOK_QUERY(INTEGRATION_HOOK_QUERY_SYSCALL_OVERRIDE, \
		(frame), 0))
#define INTEGRATION_HOOK_THREAD_CREATE_FAULT(point, process) \
	((bool)INTEGRATION_HOOK_QUERY(INTEGRATION_HOOK_QUERY_THREAD_CREATE_FAULT, \
		(point), (process)))
#define INTEGRATION_HOOK_FAULT_ENABLED(point) \
	((bool)INTEGRATION_HOOK_QUERY(INTEGRATION_HOOK_QUERY_FAULT_ENABLED, \
		(point), 0))
