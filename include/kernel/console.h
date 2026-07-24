#pragma once

#include <utils/list.h>
#include <utils/lock.h>

typedef struct console {
	const char *name;
	void (*putc)(char c);
	void (*write)(const char *data, size_t length);
	int (*getc)(void);
	raw_spinlock_t lock;
	list_node_t node;
	uint32_t active_writers;
} console_t;

#define CONSOLE_SNAPSHOT_CAPACITY 8

int console_register(console_t *con);
int console_unregister(console_t *con);

/* Internal logging-side lifetime pins. */
size_t console_snapshot(console_t **consoles, size_t capacity);
void console_release(console_t *con);
