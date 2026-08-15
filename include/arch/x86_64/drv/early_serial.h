#pragma once

typedef enum {
	EARLY_SERIAL_EMERGENCY_READY,
	EARLY_SERIAL_EMERGENCY_BYTE_BUDGET_EXHAUSTED,
	EARLY_SERIAL_EMERGENCY_POLL_BUDGET_EXHAUSTED,
} early_serial_emergency_status_t;

void early_serial_terminal_seize(void);
bool early_serial_emergency_write(const char *data, size_t length);
early_serial_emergency_status_t early_serial_emergency_status(void);
