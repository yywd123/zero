#pragma once

#include <kernel/intr.h>

typedef enum device_irq_route_kind {
	DEVICE_IRQ_ROUTE_KIND_ISA = 1,
} device_irq_route_kind_t;

/*
 * 一条已解析但尚未安装 handler 的 IRQ route。
 *
 * source 决定 controller / ctrl_data 由哪类中断后端消费；ISA 是当前第一个
 * backend，MSI/MSI-X 后续增加时走同一 install/mask/unmask 入口，不再让
 * resource grant 直接认 IOAPIC。
 */
typedef struct device_irq_route {
	device_irq_route_kind_t kind;
	uint32_t gsi;
	uintptr_t ctrl_data;
	struct irq_controller *controller;
} device_irq_route_t;

int device_irq_route_isa_acquire(uint8_t isa_irq, device_irq_route_t *out_route);
int device_irq_route_install(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data);
int device_irq_route_uninstall(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data);
/* 撤销顺序固定为 mask → uninstall；mask 失败时不拆 handler，返回错误。 */
int device_irq_route_revoke(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data);
int device_irq_route_mask(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data);
int device_irq_route_unmask(const device_irq_route_t *route, uint8_t vector,
		intr_handler_t handler, void *data);

int device_irq_route_isa(uint8_t isa_irq, uintptr_t *ctrl_data, uint32_t *gsi);
int device_irq_register_masked(uint8_t vector, intr_handler_t handler,
		void *data, uintptr_t ctrl_data);
int device_irq_unregister(uint8_t vector, intr_handler_t handler, void *data);
int device_irq_mask(uint8_t vector, intr_handler_t handler, void *data);
int device_irq_unmask(uint8_t vector, intr_handler_t handler, void *data);
