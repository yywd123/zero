#pragma once

#include <kernel/device.h>
#include <utils/list.h>

void driver_register(driver_t *drv);
void driver_init_all(void);

#define BUILTIN_DRIVER(name, ...) \
	static driver_t __builtin_drv_##name = __VA_ARGS__; \
	__attribute__((section(".builtin_drivers"), used, retain)) \
	driver_t *__builtin_drv_ptr_##name = &__builtin_drv_##name
