#include <kernel/clocksource.h>

#include <utils/debug.h>
#include <utils/atomic.h>

static clocksource_t *active_cs = NULL;
static uint64_t last_ns;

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
	uint64_t now;
	if(clocksource_ns_checked(&now)) return now;
	return atomic_load(&last_ns, ATOMIC_ACQUIRE);
}

bool clocksource_counter_ns_checked(uint64_t counter, uint64_t period_fs,
		uint64_t *out_ns) {
	if(!out_ns) return false;
	uint64_t whole;
	if(__builtin_mul_overflow(counter / 1000000, period_fs, &whole))
		return false;
	uint64_t remainder = counter % 1000000;
	uint64_t fraction = remainder * (period_fs / 1000000)
		+ remainder * (period_fs % 1000000) / 1000000;
	return !__builtin_add_overflow(whole, fraction, out_ns);
}

uint64_t clocksource_monotonic_clamp(uint64_t candidate_ns,
		uint64_t *last) {
	/* Equal timestamps are valid; a raw wrap freezes time because its duration
	 * cannot be reconstructed without a counter mask and epoch state. */
	uint64_t observed = atomic_load(last, ATOMIC_ACQUIRE);
	while(candidate_ns > observed) {
		if(atomic_compare_exchange_weak(last, &observed, candidate_ns,
				ATOMIC_ACQ_REL, ATOMIC_ACQUIRE))
			return candidate_ns;
	}
	return observed;
}

bool clocksource_ns_checked(uint64_t *out_ns) {
	clocksource_t *cs = atomic_load(&active_cs, ATOMIC_ACQUIRE);
	if(!out_ns) return false;
	if(!cs) {
		*out_ns = 0;
		return true;
	}
	uint64_t converted;
	if(!clocksource_counter_ns_checked(cs->read(), cs->period_fs, &converted))
		return false;
	*out_ns = clocksource_monotonic_clamp(converted, &last_ns);
	return true;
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
