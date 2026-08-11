#pragma once

#include <kernel/console.h>

typedef enum {
	LOG_FATAL_SNAPSHOT_OK,
	LOG_FATAL_SNAPSHOT_WRITER_ACTIVE,
	LOG_FATAL_SNAPSHOT_CHANGED,
} log_fatal_snapshot_status_t;

typedef struct {
	log_fatal_snapshot_status_t status;
	uint64_t commit_sequence;
	uint64_t total_bytes;
	uint32_t rotations;
	size_t available_bytes;
	size_t copied_bytes;
} log_fatal_snapshot_t;

void log_flush(void);
log_fatal_snapshot_t log_fatal_snapshot_tail(char *buffer, size_t capacity);
int printk(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
