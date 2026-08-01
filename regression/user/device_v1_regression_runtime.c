#include <zero/device_v1/runtime.h>

int64_t zero_synthetic_snapshot(uint64_t h, syscall_synthetic_device_snapshot_descriptor_t *d) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_SNAPSHOT, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_synthetic_propose(uint64_t h, syscall_synthetic_device_propose_descriptor_t *d) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_PROPOSE, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_synthetic_accept(uint64_t h, const syscall_synthetic_device_accept_descriptor_t *d) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_ACCEPT, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_synthetic_resource_derive(uint64_t h, const syscall_synthetic_device_resource_derive_descriptor_t *d) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_RESOURCE_DERIVE, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_synthetic_read(uint64_t h, syscall_synthetic_device_register_descriptor_t *d) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_READ, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_synthetic_write(uint64_t h, const syscall_synthetic_device_register_descriptor_t *d) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_WRITE, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_synthetic_wait(uint64_t h, syscall_synthetic_device_wait_descriptor_t *d) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_WAIT, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_synthetic_ack(uint64_t h, uint64_t s) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_ACK, h, s, 0, 0, 0, 0); }
int64_t zero_synthetic_revoke(uint64_t h) { return zero_syscall6(SYSCALL_SYNTHETIC_DEVICE_REVOKE, h, 0, 0, 0, 0, 0); }
int64_t zero_device_mmio_map(uint64_t h, const syscall_device_mmio_map_descriptor_t *d) { return zero_syscall6(SYSCALL_DEVICE_MMIO_MAP, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_device_mmio_unmap(uint64_t h) { return zero_syscall6(SYSCALL_DEVICE_MMIO_UNMAP, h, 0, 0, 0, 0, 0); }
int64_t zero_device_pio_read(uint64_t h, uint64_t o, uint32_t w) { return zero_syscall6(SYSCALL_DEVICE_PIO_READ, h, o, w, 0, 0, 0); }
int64_t zero_device_pio_write(uint64_t h, uint64_t o, uint32_t w, uint32_t v) { return zero_syscall6(SYSCALL_DEVICE_PIO_WRITE, h, o, w, v, 0, 0); }
int64_t zero_device_irq_arm(uint64_t h, uint64_t s) { return zero_syscall6(SYSCALL_DEVICE_IRQ_ARM, h, s, 0, 0, 0, 0); }
int64_t zero_device_irq_wait(uint64_t h, syscall_device_irq_wait_descriptor_t *d) { return zero_syscall6(SYSCALL_DEVICE_IRQ_WAIT, h, (uintptr_t)d, 0, 0, 0, 0); }
int64_t zero_device_irq_ack_and_unmask(uint64_t h, uint64_t s) { return zero_syscall6(SYSCALL_DEVICE_IRQ_ACK_AND_UNMASK, h, s, 0, 0, 0, 0); }
int64_t zero_device_irq_mask(uint64_t h) { return zero_syscall6(SYSCALL_DEVICE_IRQ_MASK, h, 0, 0, 0, 0, 0); }
