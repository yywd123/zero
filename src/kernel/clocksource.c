#include <kernel/clocksource.h>

#include <utils/debug.h>
#include <utils/atomic.h>

static clocksource_t *active_cs = NULL;

void clocksource_register(clocksource_t *cs) {
	if(!cs || !cs->read || cs->period_fs < 1000)
		panic("clocksource_register: invalid clocksource");
	/* 当前时钟源是启动期一次性发布的静态对象，不支持运行时替换。 */
	clocksource_t *expected = NULL;
	while(!atomic_compare_exchange_weak(&active_cs, &expected, cs,
			ATOMIC_RELEASE, ATOMIC_RELAXED)) {
		if(expected)
			panic("clocksource_register: active clocksource already registered");
		expected = NULL;
	}
}

uint64_t clocksource_read(void) {
	clocksource_t *cs = atomic_load(&active_cs, ATOMIC_ACQUIRE);
	if(!cs) return 0;
	return cs->read();
}

uint64_t clocksource_ns(void) {
	clocksource_t *cs = atomic_load(&active_cs, ATOMIC_ACQUIRE);
	if(!cs) return 0;
	uint64_t counter = cs->read();
	uint64_t period_fs = cs->period_fs;
	uint64_t a = counter / 1000000;
	uint64_t b = counter % 1000000;
	return a * period_fs + (b * period_fs) / 1000000;
}

void clocksource_busywait(uint64_t ns) {
	if(ns == 0) return;
	if(!atomic_load(&active_cs, ATOMIC_ACQUIRE))
		panic("clocksource_busywait: no active clocksource");
	uint64_t start = clocksource_ns();
	while (clocksource_ns() - start < ns) {
		asm volatile("pause");
	}
}
