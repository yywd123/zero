#pragma once

#include <stdint.h>

#include <zero/experimental/device_lease.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_device_lease_open(uint64_t bdf) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_OPEN,
		bdf, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_lease_dma_role(uint64_t lease,
		uint16_t role, uint16_t direction, uint64_t length,
		zero_experimental_device_lease_dma_role_result_t *result) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_DMA_ROLE,
		lease, role, direction, length, (uintptr_t)result, 0);
}

static inline int64_t zero_experimental_device_lease_allow(uint64_t lease) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_ALLOW,
		lease, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_lease_msix_route(uint64_t lease) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_MSIX_ROUTE,
		lease, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_lease_arm(uint64_t lease) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_ARM,
		lease, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_lease_revoke(uint64_t lease) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_REVOKE,
		lease, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_lease_wait_irq(uint64_t lease,
		uint64_t since_sequence, uint64_t deadline_ns, uint64_t flags,
		zero_experimental_device_lease_irq_event_t *event) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_LEASE_SYSCALL_WAIT_IRQ,
		lease, since_sequence, deadline_ns, flags, (uintptr_t)event, 0);
}
