#pragma once

#define IPI_FIXED 0
#define IPI_SMI (0b010)
#define IPI_NMI (0b100)
#define IPI_INIT (0b101)
#define IPI_STARTUP (0b110)
#define IPI_ASSERT BIT(6)
#define IPI_LEVEL_TRIGGER BIT(7)

#define IPI_SHORTHAND_NONE (0b00 << 18)
#define IPI_SHORTHAND_SELF (0b01 << 18)
#define IPI_SHORTHAND_ALL (0b10 << 18)
#define IPI_SHORTHAND_ALL_EXCLUDE_SELF (0b11 << 18)

#define APIC_TIMER_FREQ (100)	//  Hz
#define APIC_TIMER_INTERVAL (TIME_1S / APIC_TIMER_FREQ)

#define LVT_IDX_TIMER 0
#define LVT_IDX_THERMAL 1
#define LVT_IDX_PERF 2
#define LVT_IDX_LINT0 3
#define LVT_IDX_LINT1 4
#define LVT_IDX_ERROR 5

#define APIC_REG_ID (0x20)
#define APIC_REG_SVR (0xf0)
#define APIC_REG_EOI (0xb0)
#define APIC_REG_ISR_BASE (0x100)
#define APIC_REG_IRR_BASE (0x200)
#define APIC_REG_ESR (0x280)
#define APIC_REG_ICR (0x300)
#define APIC_REG_LVT_BASE (0x320)
#define APIC_REG_TIMER_INITIAL_COUNT (0x380)
#define APIC_REG_TIMER_CURRENT_COUNT (0x390)
#define APIC_REG_TIMER_DIVIDE (0x3e0)

#define APIC_LVT_MASKED BIT(16)
#define APIC_LVT_TIMER_PERIODIC BIT(17)
#define APIC_LVT_DELIVERY_MODE_SHIFT 8
#define APIC_LVT_DELIVERY_NMI (0b100 << APIC_LVT_DELIVERY_MODE_SHIFT)
#define APIC_ICR_SEND_PENDING BIT(12)
#define APIC_TIMER_DIVIDE_BY_ONE 0b1011
#define APIC_SPURIOUS_VECTOR 0xff
#define APIC_SOFTWARE_ENABLE BIT(8)
#define APIC_SVR_ENABLED (APIC_SOFTWARE_ENABLE | APIC_SPURIOUS_VECTOR)

void apic_init(void);
uint32_t apic_ap_init(void);

void apic_write32(uint32_t reg, uint32_t val);
void apic_write64(uint32_t reg, uint64_t val);
uint32_t apic_read32(uint32_t reg);
bool apic_vector_pending(uint8_t vector);
bool apic_vector_in_service(uint8_t vector);
bool apic_vector_quiescent(uint8_t vector);

void apic_write_lvt(uint32_t index, uint32_t val);

void apic_ipi_send(uint32_t apic_id, uint32_t ipi_type, uint8_t vector);
void apic_ipi_broadcast_excluding_self(uint8_t vector);

/*
 * BSP 的 IDT/IST/scheduler 初始化完成后启用 fatal stop 基础设施；这不表示所有 AP
 * 已经完成启动。emergency 路径不取普通锁、不依赖 clocksource；第一个调用者只向
 * 已发布 CPU_DIAG_READY 的其他 CPU 定向发送 NMI。
 */
void apic_mark_nmi_stop_available(void);
typedef struct {
	bool owner;
	bool stop_available;
	bool delivery_failed;
	uint32_t targets;
	uint32_t acknowledgements;
} apic_fatal_stop_result_t;

bool apic_fatal_stop_acknowledge(void);
bool apic_fatal_stop_owner_is_self(void);
apic_fatal_stop_result_t apic_fatal_stop_others(void);

uint32_t apic_get_self_id(void);
bool apic_uses_x2apic(void);

void apic_start_timer(void);
