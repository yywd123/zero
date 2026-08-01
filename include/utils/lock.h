#pragma once

typedef uint64_t irq_flags_t;

typedef volatile struct {
	uint32_t lock;
} raw_spinlock_t;

typedef raw_spinlock_t irq_spinlock_t;

typedef enum {
	LOCK_RANK_WAITSET_CORE = 4,
	LOCK_RANK_WAIT_QUEUE = 5,
	LOCK_RANK_DEADLINE = 7,
	LOCK_RANK_SCHEDULER = 10,
	LOCK_RANK_RESOURCE_DOMAIN = 15,
	LOCK_RANK_PROCESS_STATE = 20,
	LOCK_RANK_ADDRESS_SPACE_LIFECYCLE = 25,
	LOCK_RANK_LIFETIME = 27,
	LOCK_RANK_DEVICE_DISCOVERY = 28,
	LOCK_RANK_MEMORY_OBJECT = 30,
	LOCK_RANK_ADDRESS_SPACE = 40,
	LOCK_RANK_FUTEX_RANGE = 45,
	LOCK_RANK_CAP_DERIVATION = 60,
	LOCK_RANK_CAP_TABLE = 70,
} lock_rank_t;

typedef struct {
	irq_spinlock_t raw;
	uint16_t rank;
	const char *name;
} ranked_spinlock_t;

#define RANKED_SPINLOCK_INITIALIZER(lock_rank, lock_name) \
	{ .raw = {0}, .rank = (lock_rank), .name = (lock_name) }

void ranked_spinlock_init(ranked_spinlock_t *lock, lock_rank_t rank,
	const char *name);
irq_flags_t ranked_spinlock_acquire(ranked_spinlock_t *lock);
int ranked_spinlock_try_acquire(ranked_spinlock_t *lock, irq_flags_t *flags);
void ranked_spinlock_release(ranked_spinlock_t *lock, irq_flags_t flags);

// 实现位于src/arch/<arch>/lib/lock.S

extern void raw_spinlock_acquire(raw_spinlock_t *lock);
extern int raw_spinlock_try_acquire(raw_spinlock_t *lock);
extern void raw_spinlock_release(raw_spinlock_t *lock);

extern irq_flags_t irq_spinlock_acquire(irq_spinlock_t *lock);
extern int irq_spinlock_try_acquire(irq_spinlock_t *lock, irq_flags_t *flags);
extern void irq_spinlock_release(irq_spinlock_t *lock, irq_flags_t irq_flags);
