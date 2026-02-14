#pragma once

#define CPU_ENABLED BIT(0)
#define CPU_ONLINE BIT(1)
#define CPU_BSP BIT(63)

#define CPU_STACK_ORDER (4)

#define GDT_KERNEL_CS_IDX (1)
#define GDT_USER_CS_IDX (2)
#define GDT_USER_DS_IDX (3)
#define GDT_TSS_IDX (4)

#ifndef __ASSEMBLER__

#include <utils/list.h>

#define GDT_MAKE_SELECTOR(idx, rpl) (((idx) << 3) | (rpl & 3))

#define MAKE_GDT_CS64_ENTRY(dpl)                                               \
	(BIT(53) | BIT(47) | (((uint64_t)dpl & 3) << 45) | BIT(44) | BIT(43))
#define MAKE_GDT_DS64_ENTRY(dpl)                                               \
	(BIT(47) | (((uint64_t)dpl & 3) << 45) | BIT(44) | BIT(41))

#define PERCPU_MAX_SIZE (0x1000)

typedef struct __packed {
	uint32_t reserved0;
	uintptr_t rsp[3];
	uint64_t reserved1;
	uintptr_t ist[7];
	uint64_t reserved2;
	uint16_t reserved3;
	uint16_t iopb;
} tss_t;

typedef struct cpu_t {
	list_node_t node;
	struct cpu_t *self;	 //	为了让per_cpu访问

	uint32_t apic_id;
	uint32_t acpi_id;

	uint64_t gdt[6];
	tss_t tss;

	uint64_t flags;
} cpu_t;

static_assert(sizeof(cpu_t) <= PERCPU_MAX_SIZE);

#define per_cpu                                                                \
	({                                                                           \
		cpu_t volatile *__processor;                                               \
		__asm__ volatile("movq %%gs:%c1, %0"                                       \
										 : "=r"(__processor)                                       \
										 : "i"(offsetof(cpu_t, self)));                            \
		__processor;                                                               \
	})

void cpu_register(uint32_t apic_id, uint32_t acpi_id, uint64_t flags);
void cpu_init_self();
void cpu_wakeup_all_ap();

#endif