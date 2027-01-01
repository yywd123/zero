#pragma once

#include <stdint.h>
#include <kernel/process.h>

int64_t device_lease_open_syscall(process_t *process, uint64_t bdf);
int64_t device_lease_dma_role_syscall(process_t *process, uint64_t lease,
		uint64_t role, uint64_t direction, uint64_t length,
		uintptr_t user_result);
int64_t device_lease_allow_syscall(process_t *process, uint64_t lease);
int64_t device_lease_msix_route_syscall(process_t *process, uint64_t lease);
int64_t device_lease_arm_syscall(process_t *process, uint64_t lease);
int64_t device_lease_revoke_syscall(process_t *process, uint64_t lease);
/* 等待 lease MSI-X 中断序号变化；since_sequence 是调用者见过的序号。 */
int64_t device_lease_wait_irq_syscall(process_t *process, uint64_t lease,
		uint64_t since_sequence, uint64_t deadline_ns, uint64_t flags,
		uintptr_t user_event);
/* 进程 finalizer 调用：回收该进程仍持有的 lease；失败时保留 lease 并 fail closed。 */
void device_lease_process_exit(process_t *process);
