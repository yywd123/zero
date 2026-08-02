#pragma once

#define IPCBUF_HANDLE_INVALID 0
#define IPCBUF_METADATA_MAX_BYTES 1024U
#define IPCBUF_MAX_PAGES (IPCBUF_METADATA_MAX_BYTES / sizeof(void *))

/*
 * Phase 3 之前的内核内部原型，不是 capability 或用户 ABI：
 *
 * - handle 属于全局 namespace，无 process owner、rights 或 quota；
 * - buffer 不经过 memory-object seal/authority，用户映射固定为 RW + NX；
 * - 单个 buffer 同时最多映射到一个 address space；
 * - 不得直接发布 syscall。正式 endpoint attachment 必须改用 capability-backed
 *   memory object/mapping transaction。
 *
 * handle 是单调 64-bit ID；达到耗尽边界后停止分配，不回绕复用旧值。
 */
typedef uint64_t ipcbuf_handle_t;
struct address_space;

int ipcbuf_alloc(size_t size, ipcbuf_handle_t *out_handle);
int ipcbuf_map(ipcbuf_handle_t handle, uintptr_t vaddr);
int ipcbuf_map_auto(ipcbuf_handle_t handle, uintptr_t *out_vaddr);
int ipcbuf_unmap(ipcbuf_handle_t handle);
int ipcbuf_free(ipcbuf_handle_t handle);
/* process reaper 在 address space DRAINING 时撤销全部 IPC buffer 映射。 */
void ipcbuf_detach_address_space(struct address_space *address_space);
