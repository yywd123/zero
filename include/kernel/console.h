#pragma once

#include <utils/list.h>
#include <utils/lock.h>

typedef struct console {
	const char *name;
	void (*putc)(char c);
	int (*getc)(void);
	spinlock_t lock;
	list_node_t node;
} console_t;

extern list_node_t g_console_list;

void console_register(console_t *con);
void console_unregister(console_t *con);
