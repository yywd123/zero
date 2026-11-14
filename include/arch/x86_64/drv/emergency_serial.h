#pragma once

typedef enum {
	EMERGENCY_SERIAL_READY,
	EMERGENCY_SERIAL_BYTE_BUDGET_EXHAUSTED,
	EMERGENCY_SERIAL_POLL_BUDGET_EXHAUSTED,
} emergency_serial_status_t;

void emergency_serial_terminal_seize(void);
bool emergency_serial_write(const char *data, size_t length);
emergency_serial_status_t emergency_serial_status(void);
