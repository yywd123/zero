#pragma once

#include <kernel/kobject.h>
#include <kernel/process.h>
#include <stdint.h>

/*
 * resource grant 的 capability 层：把规则引擎的 slot 包成 kobject，装进调用者的 cap 表。
 *
 * 句柄里带 generation：规则引擎的 slot 会被复用，陈旧句柄必须失效而不是操作到新 grant。
 * 并发：规则引擎本身无锁，串行化由本层的 grant_lock 提供（所有变更都从 syscall 进来，
 * 加上对象释放回调）。
 */

typedef struct resource_grant_object {
	kobject_t object;
	uint32_t slot;
	uint32_t reserved;
	uint64_t generation;
} resource_grant_object_t;

/* 从已建立的 slot 造一个对象；成功时返回的对象带一个初始引用。 */
int resource_grant_object_create(uint32_t slot, uint64_t generation,
		resource_grant_object_t **out_grant);

/* 四个 syscall 的实现，签名与 dispatch 一致。 */
int64_t resource_grant_root_open_syscall(process_t *process, uint64_t kind);
int64_t resource_grant_create_syscall(process_t *process, uint64_t space_handle,
		uintptr_t user_request);
int64_t resource_grant_describe_syscall(process_t *process, uint64_t grant_handle,
		uintptr_t user_description);
int64_t resource_grant_release_syscall(process_t *process, uint64_t grant_handle);
int64_t resource_grant_irq_arm_syscall(process_t *process, uint64_t handle);
int64_t resource_grant_irq_delivery_read_syscall(process_t *process,
		uint64_t handle, uintptr_t user_buffer, uint64_t capacity,
		uint64_t flags);
int64_t resource_grant_irq_mask_syscall(process_t *process, uint64_t handle);
/* WAIT：阻塞等一次投递（A2-c3-2）。请求记录见 zero/experimental/resource_grant.h。 */
int64_t resource_grant_irq_wait_syscall(process_t *process, uint64_t handle,
		uintptr_t user_request);
int64_t resource_grant_irq_ack_syscall(process_t *process, uint64_t handle,
		uint64_t sequence, uint64_t reserved, uint64_t flags);
/* MMIO：把 grant 内的窗口映进调用者地址空间；撤销受 lease 记账约束。 */
int64_t resource_grant_mmio_map_syscall(process_t *process, uint64_t handle,
		uintptr_t user_request);
int64_t resource_grant_mmio_unmap_syscall(process_t *process, uint64_t handle,
		uintptr_t user_request);
int64_t resource_grant_install_syscall(process_t *process,
		uint64_t process_handle, uint64_t grant_handle);
