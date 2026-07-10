#pragma once

#define MSR_APIC_BASE 0x1b

#define IPI_FIXED 0
#define IPI_SMI (0b010)
#define IPI_NMI (0b100)
#define IPI_INIT (0b101)
#define IPI_STARTUP (0b110)
#define IPI_ASSERT BIT(6)
#define IPI_LEVEL_TRIGGER BIT(7)

#define IPI_SHORTHAND_NONE (0b00 << 8)
#define IPI_SHORTHAND_SELF (0b01 << 8)
#define IPI_SHORTHAND_ALL (0b10 << 8)
#define IPI_SHORTHAND_ALL_EXCLUDE_SELF (0b11 << 8)

#define APIC_TIMER_FREQ (10)	//  Hz
#define APIC_TIMER_INTERVAL (1000000000 / APIC_TIMER_FREQ)

#define LVT_IDX_TIMER 0
#define LVT_IDX_THERMAL 1
#define LVT_IDX_PERF 2
#define LVT_IDX_LINT0 3
#define LVT_IDX_LINT1 4
#define LVT_IDX_ERROR 5

#define APIC_REG_ID (0x20)
#define APIC_REG_SVR (0xf0)
#define APIC_REG_ESR (0x280)
#define APIC_REG_ICR (0x300)

void apic_init();
uint32_t apic_ap_init();

void apic_write32(uint32_t reg, uint32_t val);
void apic_write64(uint32_t reg, uint64_t val);
uint32_t apic_read32(uint32_t reg);
uint64_t apic_read64(uint32_t reg);

uint32_t apic_read_lvt(uint32_t index);
void apic_write_lvt(uint32_t index, uint32_t val);
void apic_mask_lvt(uint32_t index, bool enable);

void apic_send_ipi(uint32_t apic_id, uint32_t ipi_type, uint8_t vector);

uint32_t apic_get_self_id();

void apic_start_timer();