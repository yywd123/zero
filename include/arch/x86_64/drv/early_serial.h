#pragma once

void serial_init(uint16_t port, uint32_t baudrate);

void early_serial_register(void);
void early_serial_unregister(void);
void early_serial_reset(void);
void early_serial_emergency_write(const char *data, size_t length);
