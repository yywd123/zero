#include <kernel/clocksource.h>

#include <kernel/panic.h>
#include <utils/atomic.h>

static uint64_t last_ns;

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
	if(!out_ns) return false;
	uint64_t counter;
	uint64_t period_fs;
	if(!arch_time_source_read(&counter, &period_fs)) {
		/* 源尚未就绪：返回 0 而不是失败，与旧实现未注册时的语义一致。 */
		*out_ns = 0;
		return true;
	}
	uint64_t converted;
	if(!clocksource_counter_ns_checked(counter, period_fs, &converted))
		return false;
	*out_ns = clocksource_monotonic_clamp(converted, &last_ns);
	return true;
}

void clocksource_busywait(uint64_t ns) {
	if(ns == 0) return;
	uint64_t counter;
	uint64_t period_fs;
	if(!arch_time_source_read(&counter, &period_fs))
		panic("clocksource_busywait: time source is not ready");
	uint64_t start = clocksource_ns();
	while (clocksource_ns() - start < ns) {
		asm volatile("pause");
	}
}
