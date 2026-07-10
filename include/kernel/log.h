#pragma once

#include <kernel/console.h>

void log_flush(void);
void log_flush_to_console(console_t *con);
int printk(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
