#pragma once

#include <kernel/intr.h>

int device_irq_route_isa(uint8_t isa_irq, uintptr_t *ctrl_data, uint32_t *gsi);
int device_irq_register_masked(uint8_t vector, intr_handler_t handler,
	void *data, uintptr_t ctrl_data);
int device_irq_unregister(uint8_t vector, intr_handler_t handler, void *data);
int device_irq_mask(uint8_t vector, intr_handler_t handler, void *data);
int device_irq_unmask(uint8_t vector, intr_handler_t handler, void *data);
