#pragma once

/* frequency 必须能由 PIT channel 2 的 16-bit divisor 表示。 */
int beep(uint32_t frequency);
void beep_short(void);
void beep_ok(void);
void beep_error(void);

void beep_trace(void);
void beep_trace_reset(void);
void beep_trace_set(uint32_t idx);
