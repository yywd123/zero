#pragma once

#include <stdint.h>

#include <zero/experimental/device.h>
#include <zero/experimental/resource_grant.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_device_irq_arm(uint64_t grant) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ARM,
		grant, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_irq_wait(uint64_t grant,
		const zero_experimental_resource_grant_irq_wait_request_t *request) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_WAIT,
		grant, (uintptr_t)request, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_irq_delivery_read(uint64_t grant,
		zero_experimental_resource_grant_irq_delivery_t *delivery,
		uint64_t capacity, uint64_t flags) {
	return zero_syscall6(
		ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_DELIVERY_READ,
		grant, (uintptr_t)delivery, capacity, flags, 0, 0);
}

static inline int64_t zero_experimental_device_irq_ack(uint64_t grant,
		uint64_t sequence, uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ACK,
		grant, sequence, 0, flags, 0, 0);
}

static inline int64_t zero_experimental_device_irq_mask(uint64_t grant) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_MASK,
		grant, 0, 0, 0, 0, 0);
}
