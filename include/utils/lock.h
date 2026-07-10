#pragma once

typedef volatile struct {
	uint32_t lock;
	uint32_t rflags;
} spinlock_t;

// 实现位于src/arch/<arch>/lib/lock.S

extern void spinlock_acquire(spinlock_t *lock);
extern int  spinlock_try_acquire(spinlock_t *lock);
extern void spinlock_release(spinlock_t *lock);