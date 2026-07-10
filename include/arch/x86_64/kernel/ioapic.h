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

void ioapic_init();
