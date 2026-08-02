#pragma once

#include <mm/ipcbuf.h>

#define WQ_ID_INVALID 0
#define WQ_RING_MAX_BYTES 1024U
#define WQ_MAX_CAPACITY (WQ_RING_MAX_BYTES / sizeof(ipcbuf_handle_t))

typedef uint32_t wq_id_t;

/*
 * Queue IDs encode a pool slot and generation; destroyed IDs stay invalid.
 *
 * 这是内核内部、待冻结的基础设施，不是 endpoint ABI：ID 没有
 * process owner/rights/quota，队列也只保存不拥有的 ipcbuf handle 数值。
 * 在引入 capability-backed endpoint 前不得直接开放给 ring 3。
 */

typedef enum {
	WQ_WAIT_NONBLOCKING,
	WQ_WAIT_BLOCKING,
} wq_wait_mode_t;

int wq_create(uint32_t capacity, wq_id_t *out_id);
int wq_destroy(wq_id_t id);
/* 队列只保存 handle 数值，不拥有其指向的 buffer。 */
int wq_enqueue(wq_id_t id, ipcbuf_handle_t handle, wq_wait_mode_t mode);
int wq_dequeue(wq_id_t id, wq_wait_mode_t mode,
	ipcbuf_handle_t *out_handle);
