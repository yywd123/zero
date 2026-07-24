#include <kernel/wqueue.h>

#include <kernel/sched.h>

#include <mm/kmalloc.h>

#include <utils/debug.h>
#include <utils/memutils.h>
#include <utils/list.h>
#include <utils/lock.h>

#define WQ_MAX 64
#define WQ_SLOT_BITS 8
#define WQ_SLOT_MASK ((1U << WQ_SLOT_BITS) - 1)
#define WQ_GENERATION_MASK (UINT32_MAX >> WQ_SLOT_BITS)

typedef struct {
	ipcbuf_handle_t *ring;
	uint32_t         capacity;
	uint32_t         head;
	uint32_t         tail;
	uint32_t         count;
	list_node_t      read_waiters;
	list_node_t      write_waiters;
	ranked_spinlock_t lock;
	bool             used;
	bool             retired;
	bool             generation_exhausted;
	bool             destroy_complete;
	bool             closed;
	uint32_t         generation;
	uint32_t         active_ops;
} wq_t;

static wq_t wq_pool[WQ_MAX];
static irq_spinlock_t wq_pool_lock = {0};

static bool wq_id_valid(wq_id_t id) {
	uint32_t slot = id & WQ_SLOT_MASK;
	return id != WQ_ID_INVALID && slot != 0 && slot < WQ_MAX
		&& (id >> WQ_SLOT_BITS) != 0;
}

static uint32_t wq_id_slot(wq_id_t id) { return id & WQ_SLOT_MASK; }
static uint32_t wq_id_generation(wq_id_t id) { return id >> WQ_SLOT_BITS; }
static wq_id_t wq_id_make(uint32_t slot, uint32_t generation) {
	return (generation << WQ_SLOT_BITS) | slot;
}

static int wq_operation_get(wq_id_t id, wq_t **out_wq) {
	if(!out_wq || !wq_id_valid(id)) return -EBADF;
	*out_wq = NULL;
	uint32_t slot = wq_id_slot(id);
	irq_flags_t flags = irq_spinlock_acquire(&wq_pool_lock);
	wq_t *wq = &wq_pool[slot];
	if(!wq->used || wq->retired
			|| wq->generation != wq_id_generation(id)) {
		irq_spinlock_release(&wq_pool_lock, flags);
		return -EBADF;
	}
	wq->active_ops++;
	*out_wq = wq;
	irq_spinlock_release(&wq_pool_lock, flags);
	return 0;
}

static void wq_operation_put(wq_t *wq) {
	ipcbuf_handle_t *ring = NULL;
	irq_flags_t flags = irq_spinlock_acquire(&wq_pool_lock);
	if(!wq || wq->active_ops == 0)
		panic("wqueue: operation reference underflow");
	wq->active_ops--;
	if(wq->retired && wq->destroy_complete && wq->active_ops == 0) {
		ring = wq->ring;
		wq->ring = NULL;
		wq->retired = false;
	}
	irq_spinlock_release(&wq_pool_lock, flags);
	if(ring) kfree(ring);
}

static void wq_operation_cancel(void *context) {
	wq_operation_put(context);
}

static bool wq_wait_mode_valid(wq_wait_mode_t mode) {
	return mode == WQ_WAIT_NONBLOCKING || mode == WQ_WAIT_BLOCKING;
}

int wq_create(uint32_t capacity, wq_id_t *out_id) {
	if(!out_id || capacity == 0) return -EINVAL;
	*out_id = WQ_ID_INVALID;
	if(capacity > KMALLOC_MAX_OBJECT_SIZE / sizeof(ipcbuf_handle_t))
		return -E2BIG;
	ipcbuf_handle_t *ring = kmalloc(capacity * sizeof(ipcbuf_handle_t), 0);
	if(!ring) return -ENOMEM;

	irq_flags_t irq_flags = irq_spinlock_acquire(&wq_pool_lock);
	for(uint32_t i = 1; i < WQ_MAX; i++) {
		if(wq_pool[i].used || wq_pool[i].retired
				|| wq_pool[i].generation_exhausted)
			continue;

		wq_pool[i].ring = ring;
		wq_pool[i].capacity = capacity;
		wq_pool[i].head = 0;
		wq_pool[i].tail = 0;
		wq_pool[i].count = 0;
		wq_pool[i].used = true;
		wq_pool[i].retired = false;
		wq_pool[i].destroy_complete = false;
		wq_pool[i].closed = false;
		wq_pool[i].active_ops = 0;
		wq_pool[i].generation++;
		if(wq_pool[i].generation == 0
				|| wq_pool[i].generation > WQ_GENERATION_MASK)
			panic("wqueue: allocated exhausted generation slot=%u", i);
		ranked_spinlock_init(&wq_pool[i].lock, LOCK_RANK_WAIT_QUEUE,
			"wait_queue");
		list_init(&wq_pool[i].read_waiters);
		list_init(&wq_pool[i].write_waiters);

		*out_id = wq_id_make(i, wq_pool[i].generation);
		irq_spinlock_release(&wq_pool_lock, irq_flags);
		return 0;
	}
	irq_spinlock_release(&wq_pool_lock, irq_flags);
	kfree(ring);
	return -ENOSPC;
}

int wq_destroy(wq_id_t id) {
	if(!wq_id_valid(id)) return -EBADF;

	uint32_t slot = wq_id_slot(id);
	irq_flags_t pool_flags = irq_spinlock_acquire(&wq_pool_lock);
	wq_t *wq = &wq_pool[slot];
	if(!wq->used || wq->retired
			|| wq->generation != wq_id_generation(id)) {
		irq_spinlock_release(&wq_pool_lock, pool_flags);
		return -EBADF;
	}
	wq->used = false;
	wq->retired = true;
	if(wq->generation == WQ_GENERATION_MASK)
		wq->generation_exhausted = true;
	irq_spinlock_release(&wq_pool_lock, pool_flags);

	irq_flags_t irq_flags = ranked_spinlock_acquire(&wq->lock);
	wq->closed = true;
	sched_wake_all(&wq->read_waiters);
	sched_wake_all(&wq->write_waiters);
	ranked_spinlock_release(&wq->lock, irq_flags);

	ipcbuf_handle_t *ring = NULL;
	pool_flags = irq_spinlock_acquire(&wq_pool_lock);
	wq->destroy_complete = true;
	if(wq->active_ops == 0) {
		ring = wq->ring;
		wq->ring = NULL;
		wq->retired = false;
	}
	irq_spinlock_release(&wq_pool_lock, pool_flags);
	if(ring) kfree(ring);
	return 0;
}

int wq_enqueue(wq_id_t id, ipcbuf_handle_t handle, wq_wait_mode_t mode) {
	if(!wq_id_valid(id) || handle == IPCBUF_HANDLE_INVALID) return -EINVAL;
	if(!wq_wait_mode_valid(mode)) return -EINVAL;

	wq_t *wq;
	int ret = wq_operation_get(id, &wq);
	if(ret != 0) return ret;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&wq->lock);

	if(wq->closed) {
		ranked_spinlock_release(&wq->lock, irq_flags);
		wq_operation_put(wq);
		return -EBADF;
	}

	while(wq->count >= wq->capacity) {
		if(mode == WQ_WAIT_NONBLOCKING) {
			ranked_spinlock_release(&wq->lock, irq_flags);
			wq_operation_put(wq);
			return -EAGAIN;
		}

		sched_block_current_on_locked(&wq->write_waiters, &wq->lock,
			wq_operation_cancel, wq);
		ranked_spinlock_release(&wq->lock, irq_flags);
		sched_yield();
		sched_wait_complete_current();
		irq_flags = ranked_spinlock_acquire(&wq->lock);

		if(wq->closed) {
			ranked_spinlock_release(&wq->lock, irq_flags);
			wq_operation_put(wq);
			return -EPIPE;
		}
	}

	wq->ring[wq->tail] = handle;
	wq->tail = (wq->tail + 1) % wq->capacity;
	wq->count++;

	/* 一个新元素只能满足一个 reader。 */
	sched_wake_one(&wq->read_waiters);

	ranked_spinlock_release(&wq->lock, irq_flags);
	wq_operation_put(wq);
	return 0;
}

int wq_dequeue(wq_id_t id, wq_wait_mode_t mode,
	ipcbuf_handle_t *out_handle) {
	if(!out_handle || !wq_id_valid(id) || !wq_wait_mode_valid(mode))
		return -EINVAL;
	*out_handle = IPCBUF_HANDLE_INVALID;

	wq_t *wq;
	int ret = wq_operation_get(id, &wq);
	if(ret != 0) return ret;

	irq_flags_t irq_flags = ranked_spinlock_acquire(&wq->lock);

	if(wq->closed) {
		ranked_spinlock_release(&wq->lock, irq_flags);
		wq_operation_put(wq);
		return -EBADF;
	}

	while(wq->count == 0) {
		if(mode == WQ_WAIT_NONBLOCKING) {
			ranked_spinlock_release(&wq->lock, irq_flags);
			wq_operation_put(wq);
			return -EAGAIN;
		}

		sched_block_current_on_locked(&wq->read_waiters, &wq->lock,
			wq_operation_cancel, wq);
		ranked_spinlock_release(&wq->lock, irq_flags);
		sched_yield();
		sched_wait_complete_current();
		irq_flags = ranked_spinlock_acquire(&wq->lock);

		if(wq->closed) {
			ranked_spinlock_release(&wq->lock, irq_flags);
			wq_operation_put(wq);
			return -EPIPE;
		}
	}

	*out_handle = wq->ring[wq->head];
	wq->head = (wq->head + 1) % wq->capacity;
	wq->count--;

	/* 一个新空位只能满足一个 writer。 */
	sched_wake_one(&wq->write_waiters);

	ranked_spinlock_release(&wq->lock, irq_flags);
	wq_operation_put(wq);
	return 0;
}
