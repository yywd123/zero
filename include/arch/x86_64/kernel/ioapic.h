#pragma once

#include <kernel/intr.h>

#define IOAPIC_REG_INDEX  0x00
#define IOAPIC_REG_DATA   0x10
#define IOAPIC_ID         0x00
#define IOAPIC_VER        0x01
#define IOAPIC_REDIR_TBL  0x10

#define IOAPIC_REDIR_MASKED  BIT(16)
#define IOAPIC_REDIR_TRIGGER BIT(15)
#define IOAPIC_REDIR_ACTIVE  BIT(13)

extern struct irq_controller g_ioapic_controller;

void ioapic_init(void);
bool ioapic_gsi_valid(uint32_t gsi);

/*
 * ioapic ctrl_data 的高位标记：低位是 GSI。install 时翻译成 redirection
 * entry 的 polarity/trigger 位。这两个位是 irq_route 与 ioapic 之间的
 * 传输契约，定义在 arch header，不在实现文件里各写一份。
 */
#define IOAPIC_CTRL_ACTIVE_LOW BIT(32)
#define IOAPIC_CTRL_LEVEL BIT(33)

/* Translate an ordinary ISA IRQ using active-high/edge defaults. */
int ioapic_isa_irq_route(uint8_t irq, uintptr_t *ctrl_data,
	uint32_t *gsi);
/* Translate ACPI SCI using its active-low/level defaults. */
int ioapic_sci_irq_route(uint32_t irq, uintptr_t *ctrl_data,
	uint32_t *gsi);
