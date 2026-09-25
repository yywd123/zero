#pragma once

/*
 * 时间基的唯一 owner 是这一对声明：通用层拥有换算、单调与忙等，
 * arch 只负责"读原始计数器 + 告知每刻度多少飞秒"。
 *
 * 依赖方向是 arch → kernel：arch 实现本头声明的接口，通用层不认识任何具体源。
 * 因此新增平台不需要修改通用层，也不需要函数指针或运行时注册。
 *
 * 精度差异不是隐藏假设：每刻度飞秒数由实现显式给出，换算用同一公式。
 * x86 的 HPET 与将来某平台的常驻计数器给出不同的值，通用层行为不变。
 */

/* arch 必须实现。成功时写出原始计数器读数与该源的每刻度飞秒数；
 * 源尚未就绪（例如 MMIO 窗口还没建立）时返回 false，
 * 此时读时间退化为"返回上次值或 0"，与旧实现的未注册语义一致。 */
bool arch_time_source_read(uint64_t *out_counter, uint64_t *out_period_fs);

uint64_t clocksource_ns(void);
bool clocksource_counter_ns_checked(uint64_t counter, uint64_t period_fs,
	uint64_t *out_ns);
uint64_t clocksource_monotonic_clamp(uint64_t candidate_ns,
	uint64_t *last_ns);
bool clocksource_ns_checked(uint64_t *out_ns);
void clocksource_busywait(uint64_t ns);
