#pragma once

#if !ZERO_DEVICE_V1_REGRESSION
#error "Device V1 manager protocol is private regression ABI"
#endif

#include <service/experimental/spawn.h>
#include <service/experimental/spawn_runtime.h>
#include <zero/experimental/native_image.h>
#include <zero/device_v1/abi.h>
#include <zero/device_v1/synthetic_driver.h>

#define ZERO_SYNTHETIC_MANAGER_V1_WIRE_CAPACITY (32U * 1024U)

typedef struct zero_synthetic_manager_v1_config {
	uint64_t manager;
	uint64_t resource_domain;
	uint64_t manager_process;
	uint64_t child_code_address;
	uint64_t child_bootstrap_address;
	uint64_t child_stack_address;
	uint64_t loader_staging_address;
	uint64_t audit_cookie_base;
	uint16_t device_index;
	uint16_t reserved0;
	uint32_t reserved1;
	volatile uint64_t *diagnostic_words;
	const uint8_t *driver_image;
	size_t driver_image_size;
} zero_synthetic_manager_v1_config_t;

typedef struct zero_synthetic_manager_v1_workspace {
	const zero_synthetic_manager_v1_config_t *active_config;
	zero_experimental_native_image_t image;
	alignas(8) uint8_t wire[ZERO_SYNTHETIC_MANAGER_V1_WIRE_CAPACITY];
	spawn_result_t spawn;
	spawn_transaction_t transaction;
	spawn_cap_install_t installs[4];
	syscall_synthetic_device_snapshot_descriptor_t snapshot;
	syscall_synthetic_device_snapshot_descriptor_t irq_snapshot;
	uint64_t command;
	uint64_t reply;
	uint64_t claim;
	uint64_t resource;
	uint64_t irq_resource;
	uint64_t wire_size;
	uint64_t generation;
	uint32_t failure_stage;
	uint32_t diagnostic_stage;
} zero_synthetic_manager_v1_workspace_t;

int zero_synthetic_manager_v1_verify_lifecycle(
	const zero_synthetic_manager_v1_config_t *config,
	zero_synthetic_manager_v1_workspace_t *workspace);
