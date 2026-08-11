#pragma once

void early_serial_init(void);
void early_serial_terminal_seize(void);

void early_serial_register(void);
void early_serial_unregister(void);
void early_serial_reset(void);
void early_serial_emergency_write(const char *data, size_t length);
