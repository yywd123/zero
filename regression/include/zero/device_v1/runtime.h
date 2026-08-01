#pragma once

#if !ZERO_DEVICE_V1_REGRESSION
#error "Device V1 runtime is available only to dedicated regression targets"
#endif

#include <zero/runtime.h>
#include <zero/device_v1/abi.h>

int64_t zero_synthetic_snapshot(uint64_t manager,
	syscall_synthetic_device_snapshot_descriptor_t *descriptor);
int64_t zero_synthetic_propose(uint64_t manager,
	syscall_synthetic_device_propose_descriptor_t *descriptor);
int64_t zero_synthetic_accept(uint64_t manager,
	const syscall_synthetic_device_accept_descriptor_t *descriptor);
int64_t zero_synthetic_resource_derive(uint64_t claim,
	const syscall_synthetic_device_resource_derive_descriptor_t *descriptor);
int64_t zero_synthetic_read(uint64_t resource,
	syscall_synthetic_device_register_descriptor_t *descriptor);
int64_t zero_synthetic_write(uint64_t resource,
	const syscall_synthetic_device_register_descriptor_t *descriptor);
int64_t zero_synthetic_wait(uint64_t resource,
	syscall_synthetic_device_wait_descriptor_t *descriptor);
int64_t zero_synthetic_ack(uint64_t resource, uint64_t sequence);
int64_t zero_synthetic_revoke(uint64_t claim);
int64_t zero_device_mmio_map(uint64_t resource,
	const syscall_device_mmio_map_descriptor_t *descriptor);
int64_t zero_device_mmio_unmap(uint64_t mapping);
int64_t zero_device_pio_read(uint64_t resource, uint64_t offset, uint32_t width);
int64_t zero_device_pio_write(uint64_t resource, uint64_t offset,
	uint32_t width, uint32_t value);
int64_t zero_device_irq_arm(uint64_t resource, uint64_t acknowledged_sequence);
int64_t zero_device_irq_wait(uint64_t resource,
	syscall_device_irq_wait_descriptor_t *descriptor);
int64_t zero_device_irq_ack_and_unmask(uint64_t resource, uint64_t sequence);
int64_t zero_device_irq_mask(uint64_t resource);
