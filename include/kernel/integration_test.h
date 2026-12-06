#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
	ROOT_BOOTSTRAP_QUOTAS,
	ROOT_BOOTSTRAP_PROCESS_CREATED,
	ROOT_BOOTSTRAP_MAPPING_INSTALLED,
	ROOT_BOOTSTRAP_BEFORE_START,
	ROOT_BOOTSTRAP_ROLLBACK_SETTLED,
	ROOT_BOOTSTRAP_BEFORE_CAP_CLEANUP,
	ROOT_BOOTSTRAP_PTE_INSTALLED,
} root_bootstrap_observation_t;

typedef enum {
	INTEGRATION_HOOK_EVENT_INJECT,
	INTEGRATION_HOOK_EVENT_SCHED_COMMITTED,
	INTEGRATION_HOOK_EVENT_ADDRESS_SPACE_LAST_RELEASE,
	INTEGRATION_HOOK_EVENT_WAIT_CALLBACK,
	INTEGRATION_HOOK_EVENT_FATAL_OWNER_READY,
	INTEGRATION_HOOK_EVENT_FATAL_OWNER_NMI_HANDLED,
	INTEGRATION_HOOK_EVENT_PANIC_EXIT,
	INTEGRATION_HOOK_EVENT_ROOT_BOOTSTRAP_STAGE,
} integration_hook_event_t;

typedef enum {
	INTEGRATION_HOOK_QUERY_SYSCALL_OVERRIDE,
	INTEGRATION_HOOK_QUERY_THREAD_CREATE_FAULT,
	INTEGRATION_HOOK_QUERY_FAULT_ENABLED,
	INTEGRATION_HOOK_QUERY_ROOT_MAPPING_METADATA_FAULT,
} integration_hook_query_t;

typedef enum {
	INTEGRATION_HOOK_WAIT_PROCESS,
	INTEGRATION_HOOK_WAIT_CAPABILITY_DEPENDENCY,
} integration_hook_wait_kind_t;

typedef enum integration_test_injection_id {
	INTEGRATION_TEST_INJECTION_BOUNDARY = 0,
	INTEGRATION_TEST_INJECTION_SCHED_PREPARE,
	INTEGRATION_TEST_INJECTION_SCHED_COMMIT,
	INTEGRATION_TEST_INJECTION_AP_PARTIAL_START_FATAL,
	INTEGRATION_TEST_INJECTION_FATAL_OWNER_NMI,
	INTEGRATION_TEST_INJECTION_FATAL_UART_BUSY,
	INTEGRATION_TEST_INJECTION_FATAL_STOP,
	INTEGRATION_TEST_INJECTION_COUNT,
} integration_test_injection_id_t;

typedef struct integration_test_runtime_config integration_test_runtime_config_t;

#ifdef QEMU_INTEGRATION_TEST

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
bool integration_test_injection_enabled(integration_test_injection_id_t id);
void integration_test_inject(integration_test_injection_id_t id);
void integration_test_thread_create_fault_arm(uint32_t point);
void integration_test_phase4_fault_hit(uint32_t point);
uint32_t integration_test_phase4_fault_hits(void);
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
#define INTEGRATION_HOOK_FATAL_OWNER_READY() \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_FATAL_OWNER_READY, 0, 0)
#define INTEGRATION_HOOK_FATAL_OWNER_NMI_HANDLED() \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_FATAL_OWNER_NMI_HANDLED, 0, 0)
#define INTEGRATION_HOOK_PANIC_EXIT(transport_status) \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_PANIC_EXIT, \
		(transport_status), 0)

#define INTEGRATION_HOOK_SYSCALL_OVERRIDE(frame) \
	((bool)INTEGRATION_HOOK_QUERY(INTEGRATION_HOOK_QUERY_SYSCALL_OVERRIDE, \
		(frame), 0))
#define INTEGRATION_HOOK_THREAD_CREATE_FAULT(point, process) \
	((bool)INTEGRATION_HOOK_QUERY(INTEGRATION_HOOK_QUERY_THREAD_CREATE_FAULT, \
		(point), (process)))
#define INTEGRATION_HOOK_ROOT_BOOTSTRAP_STAGE(point, subject) \
	INTEGRATION_HOOK_EMIT(INTEGRATION_HOOK_EVENT_ROOT_BOOTSTRAP_STAGE, point, subject)
#define INTEGRATION_HOOK_ROOT_MAPPING_METADATA_FAULT() \
	((bool)INTEGRATION_HOOK_QUERY(INTEGRATION_HOOK_QUERY_ROOT_MAPPING_METADATA_FAULT, 0, 0))

#define INTEGRATION_HOOK_FAULT_ENABLED(point) \
	((bool)INTEGRATION_HOOK_QUERY(INTEGRATION_HOOK_QUERY_FAULT_ENABLED, \
		(point), 0))
