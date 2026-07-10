#pragma once

typedef struct clocksource {
	const char *name;
	uint64_t (*read)(void);
	uint64_t period_fs;  // 飞秒/tick，原始值不做精度削
} clocksource_t;

void clocksource_init(void);
void clocksource_register(clocksource_t *cs);
void clocksource_unregister(void);
uint64_t clocksource_read(void);
uint64_t clocksource_ns(void);
void clocksource_busywait(uint64_t ns);
