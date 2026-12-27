#pragma once

#ifndef __ASSEMBLER__

struct irq_controller {
	void (*ack)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
	void (*mask)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
	void (*unmask)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
	void (*install)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
	void (*uninstall)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
};

typedef struct intr_regs_frame *(*intr_handler_t)(struct intr_regs_frame *frame, void *data);

/* 注册表只保存 handler data 和 controller 指针，调用者必须保证其长期有效。 */
int intr_register_handler(uint8_t vector, intr_handler_t handler, void *data);
int irq_register(uint8_t vector, intr_handler_t handler, void *data,
	struct irq_controller *controller, uintptr_t ctrl_data);
/* Install an IRQ route without opening the interrupt gate. */
int irq_register_masked(uint8_t vector, intr_handler_t handler, void *data,
	struct irq_controller *controller, uintptr_t ctrl_data);
/* mask/uninstall IRQ，并等待已经进入 handler 的 CPU 退出；self handler 返回 -EDEADLK。 */
int irq_unregister(uint8_t vector, intr_handler_t handler, void *data);
int irq_mask(uint8_t vector, intr_handler_t handler, void *data);
int irq_unmask(uint8_t vector, intr_handler_t handler, void *data);
/* 最近一次 external vector EOI 的单调代次，用于验证 handler/dispatcher 完成。 */
int intr_eoi_generation(uint8_t vector, uint64_t *generation);

void intr_init(void);

#endif

#include_next <kernel/intr.h>
