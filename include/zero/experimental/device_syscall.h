#pragma once

#include <zero/experimental/device.h>
#include <zero/runtime.h>

static inline int64_t zero_experimental_device_publish(uint64_t catalog,
		const zero_experimental_device_publish_request_t *request) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PUBLISH, catalog,
		(uintptr_t)request, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_catalog_scan(uint64_t catalog) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_SCAN,
		catalog, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_scan_next(uint64_t scan,
		zero_experimental_device_scan_next_descriptor_t *descriptor) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_SCAN_NEXT,
		scan, (uintptr_t)descriptor, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_view_describe(uint64_t view,
		uint32_t cursor, void *buffer, uint32_t capacity, uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_DESCRIBE,
		view, cursor, (uintptr_t)buffer, capacity, flags, 0);
}

static inline int64_t zero_experimental_device_view_revalidate(uint64_t view) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_REVALIDATE,
		view, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_claim_propose(uint64_t catalog,
		uint64_t view, uint64_t target_process, const void *profile_records,
		uint32_t profile_bytes, uint64_t expiry_ns) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CLAIM_PROPOSE,
		catalog, view, target_process, (uintptr_t)profile_records, profile_bytes,
		expiry_ns);
}

static inline int64_t zero_experimental_device_proposal_describe(
		uint64_t proposal, uint32_t cursor, void *buffer, uint32_t capacity,
		uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PROPOSAL_DESCRIBE,
		proposal, cursor, (uintptr_t)buffer, capacity, flags, 0);
}

static inline int64_t zero_experimental_device_receipt_open(uint64_t catalog,
		zero_experimental_device_identity_t request_identity) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_OPEN,
		catalog, request_identity.low, request_identity.high, 0, 0, 0);
}

static inline int64_t zero_experimental_device_receipt_state_read(
		uint64_t receipt, void *buffer, uint32_t capacity, uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_STATE_READ,
		receipt, (uintptr_t)buffer, capacity, flags, 0, 0);
}

static inline int64_t zero_experimental_device_receipt_forget(
		uint64_t receipt) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_FORGET,
		receipt, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_claim_commit(uint64_t proposal) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CLAIM_COMMIT,
		proposal, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_mmio_map(uint64_t resource,
		const zero_experimental_device_mmio_map_request_t *request) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_MMIO_MAP,
		resource, (uintptr_t)request, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_mmio_unmap(uint64_t mapping) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_MMIO_UNMAP,
		mapping, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_catalog_open(void) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_OPEN,
		0, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_control_state_read(
		uint64_t control, void *buffer, uint32_t capacity, uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CONTROL_STATE_READ,
		control, (uintptr_t)buffer, capacity, flags, 0, 0);
}

static inline int64_t zero_experimental_device_state_wait(uint64_t object,
		uint64_t observed_sequence, uint64_t deadline_ns, uint64_t wait_token,
		uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_STATE_WAIT,
		object, observed_sequence, deadline_ns, wait_token, flags, 0);
}

static inline int64_t zero_experimental_device_control_revoke(
		uint64_t control, uint32_t reason, uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CONTROL_REVOKE,
		control, reason, flags, 0, 0, 0);
}

static inline int64_t zero_experimental_device_bundle_describe(
		uint64_t bundle, uint32_t cursor, void *buffer, uint32_t capacity,
		uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_BUNDLE_DESCRIBE,
		bundle, cursor, (uintptr_t)buffer, capacity, flags, 0);
}

static inline int64_t zero_experimental_device_pio_read(uint64_t resource,
		uint64_t offset, uint32_t width) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_READ,
		resource, offset, width, 0, 0, 0);
}

static inline int64_t zero_experimental_device_pio_write(uint64_t resource,
		uint64_t offset, uint32_t width, uint32_t value) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_WRITE,
		resource, offset, width, value, 0, 0);
}

static inline int64_t zero_experimental_device_irq_arm(uint64_t irq) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ARM,
		irq, 0, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_irq_wait(uint64_t irq,
		const zero_experimental_device_irq_wait_request_t *request) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_WAIT,
		irq, (uintptr_t)request, 0, 0, 0, 0);
}

static inline int64_t zero_experimental_device_irq_delivery_read(uint64_t irq,
		void *buffer, uint32_t capacity, uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_DELIVERY_READ,
		irq, (uintptr_t)buffer, capacity, flags, 0, 0);
}

static inline int64_t zero_experimental_device_irq_ack(uint64_t irq,
		zero_experimental_device_identity_t identity, uint32_t flags) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ACK,
		irq, identity.low, identity.high, flags, 0, 0);
}

static inline int64_t zero_experimental_device_irq_mask(uint64_t irq) {
	return zero_syscall6(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_MASK,
		irq, 0, 0, 0, 0, 0);
}
