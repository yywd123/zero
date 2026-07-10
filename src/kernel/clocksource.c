#include <kernel/clocksource.h>
#include <utils/lock.h>

static clocksource_t *active_cs;
static spinlock_t cs_lock;
static uint64_t period_ps;  // period_ps = period_fs / 1000, cached

void clocksource_init(void) {
	active_cs = NULL;
}

void clocksource_register(clocksource_t *cs) {
	spinlock_acquire(&cs_lock);
	active_cs = cs;
	period_ps = cs->period_fs / 1000;
	spinlock_release(&cs_lock);
}

void clocksource_unregister(void) {
	spinlock_acquire(&cs_lock);
	active_cs = NULL;
	spinlock_release(&cs_lock);
}

uint64_t clocksource_read(void) {
	if (!active_cs) return 0;
	return active_cs->read();
}

uint64_t clocksource_ns(void) {
	if (!active_cs) return 0;
	return (active_cs->read() / 1000) * period_ps;
}

void clocksource_busywait(uint64_t ns) {
	uint64_t start = clocksource_ns();
	while (clocksource_ns() - start < ns) {
		asm volatile("pause");
	}
}
