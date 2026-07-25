/*
 * RAM memory object 的 capability 操作。
 *
 * 这是旧 ipcbuf 全局 handle 的替代入口：handle 只在所属 process 中有效，
 * 每次操作都重新检查 object type 和 rights。
 */
#pragma once

#include <kernel/capability.h>
#include <kernel/process.h>

#include <mm/memory_object.h>
#include <mm/memory_slice.h>

int memory_capability_create(process_t *process, size_t size,
	uint64_t rights, uint32_t flags, cap_handle_t *out_handle);
int memory_capability_map(process_t *process, cap_handle_t handle,
	uintptr_t vaddr, uint32_t protections);
int memory_capability_map_process(process_t *source_process,
	cap_handle_t memory_handle, process_t *target_process,
	uintptr_t vaddr, uint32_t protections);
int memory_capability_unmap(process_t *process, cap_handle_t handle);
int memory_capability_protect(process_t *process, cap_handle_t handle,
	uint32_t protections);
int memory_capability_seal(process_t *process, cap_handle_t handle,
	size_t offset, size_t length, uint8_t seals);
int memory_capability_duplicate(process_t *process, cap_handle_t source,
	uint64_t rights, uint32_t flags, cap_handle_t *out_handle);
int memory_capability_derive(process_t *source_process, cap_handle_t source,
	process_t *target_process, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle);
int memory_capability_move(process_t *source_process, cap_handle_t source,
	process_t *target_process, uint64_t rights, uint32_t flags,
	cap_handle_t *out_handle);
int memory_capability_close(process_t *process, cap_handle_t handle);
int memory_capability_revoke(process_t *process, cap_handle_t handle);
