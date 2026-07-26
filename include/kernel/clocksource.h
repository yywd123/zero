#pragma once

typedef struct clocksource {
	const char *name;
	uint64_t (*read)(void);
	uint64_t period_fs;  // 每一刻经过的飞秒数
} clocksource_t;

/* 启动期一次性发布静态 clocksource；当前不支持运行时替换或注销。 */
void clocksource_register(clocksource_t *cs);
uint64_t clocksource_read(void);
uint64_t clocksource_ns(void);
bool clocksource_counter_ns_checked(uint64_t counter, uint64_t period_fs,
	uint64_t *out_ns);
uint64_t clocksource_monotonic_clamp(uint64_t candidate_ns,
	uint64_t *last_ns);
bool clocksource_ns_checked(uint64_t *out_ns);
void clocksource_busywait(uint64_t ns);
