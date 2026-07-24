#pragma once

#include <kernel/console.h>

void log_flush(void);
int printk(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
