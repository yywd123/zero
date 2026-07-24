#pragma once

#include <kernel/device.h>

typedef struct {
  device_t meta;
} platform_device_t;

extern bus_t g_platform_bus;

void platform_bus_init(void);
platform_device_t *platform_device_register(const char *name, device_t *parent);
