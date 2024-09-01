#pragma once

#include <base.h>

#define IPI_FIXED 0
#define IPI_SMI (0b010)
#define IPI_NMI (0b100)
#define IPI_INIT (0b101)
#define IPI_STARTUP (0b110)
#define IPI_ASSERT BIT(6)
#define IPI_LEVEL_TRIGGER BIT(7)

void apic_init();
uint32_t apic_ap_init();

void lapic_write32(uint32_t reg, uint32_t val);
void lapic_write64(uint32_t reg, uint64_t val);
uint32_t lapic_read32(uint32_t reg);
uint64_t lapic_read64(uint32_t reg);

uint32_t apic_read_lapic_lvt(uint32_t index);
void apic_write_lapic_lvt(uint32_t index, uint32_t val);
void apic_mask_lapic_lvt(uint32_t index, bool enable);

void apic_send_ipi(uint32_t apic_id, uint32_t ipi_type, uint8_t vector);

uint32_t apic_get_self_apic_id();