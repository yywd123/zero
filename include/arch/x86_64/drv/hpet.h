#pragma once

/* 建立 bootstrap 时间源（x86: ACPI HPET）。
 * 它不再"注册"到通用层 —— 通用层通过 arch_time_source_read() 直接取用。 */
void hpet_time_source_init(void);
