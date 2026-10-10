#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <integration/manifest.h>

struct address_space;
struct process;
struct thread;

bool integration_test_wait_yield_override(int64_t *result);
void integration_test_inject(integration_test_injection_id_t id);
[[noreturn]] void integration_test_panic_exit(uintptr_t transport_status);
void integration_test_wait_formal_callback(bool dependency);
void integration_test_scheduler_commit(void);
void integration_test_address_space_last_release(void);
void integration_test_thread_fault_arm(uint32_t point);
bool integration_test_thread_fault(uint32_t point, struct process *process);
void integration_test_device_interrupt_eoi(uint8_t vector);
void integration_test_device_init(void);
void integration_test_root_bootstrap_stage(root_bootstrap_observation_t point, uintptr_t subject);
bool integration_test_root_mapping_metadata_fault(void);
void integration_test_device_residency_enter(struct thread *owner_thread,
	struct address_space *address_space);
void integration_test_device_residency_leave(void);
uint32_t integration_test_device_residency_cpu(void);
uint64_t integration_test_device_residency_generation(void);
