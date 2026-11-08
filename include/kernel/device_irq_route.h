#pragma once

#include <kernel/intr.h>

int device_irq_route_isa(uint8_t isa_irq, uintptr_t *ctrl_data, uint32_t *gsi);
/*
 * 按设备声明的 trigger/polarity 路由。MADT 的 ISA 默认是 edge/high，
 * 但对已被固件描述为 level/low 的设备必须服从 evidence，不能拿总线
 * 默认值覆盖它。返回 -ENOTSUP 表示组合不受支持，调用者不得降级。
 */
int device_irq_route_isa_typed(uint8_t isa_irq, uint32_t trigger,
	uint32_t polarity, uintptr_t *ctrl_data, uint32_t *gsi);
int device_irq_register_masked(uint8_t vector, intr_handler_t handler,
	void *data, uintptr_t ctrl_data);
int device_irq_unregister(uint8_t vector, intr_handler_t handler, void *data);
int device_irq_mask(uint8_t vector, intr_handler_t handler, void *data);
int device_irq_unmask(uint8_t vector, intr_handler_t handler, void *data);
