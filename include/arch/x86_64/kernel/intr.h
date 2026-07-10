#pragma once

typedef struct intr_regs_frame intr_regs_frame_t;

typedef void (*intr_handler_t)(intr_regs_frame_t *frame, void *data);

struct irq_controller {
	void (*ack)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
	void (*mask)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
	void (*unmask)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
	void (*install)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
	void (*uninstall)(struct irq_controller *ctrl, uintptr_t ctrl_data, uint8_t vector);
};

typedef struct __packed {
	uint64_t rax;
	uint64_t rbx;
	uint64_t rcx;
	uint64_t rdx;
	uint64_t rsi;
	uint64_t rdi;
	uint64_t rbp;
	uint64_t r8;
	uint64_t r9;
	uint64_t r10;
	uint64_t r11;
	uint64_t r12;
	uint64_t r13;
	uint64_t r14;
	uint64_t r15;
} regs_block_t;

struct intr_regs_frame {
	uint64_t cr3;
	uint8_t fxsave_buf[512];
	regs_block_t regs;

	uint64_t irq_index;
	uint64_t err_code;

	uint64_t rip;
	uint64_t cs;
	uint64_t rflags;
	uint64_t rsp;
	uint64_t ss;
} __attribute__((packed));

int intr_register_handler(uint8_t vector, intr_handler_t handler, void *data);
int irq_register(uint8_t vector, intr_handler_t handler, void *data,
	struct irq_controller *controller, uintptr_t ctrl_data);

void intr_init();
void intr_load_idt();