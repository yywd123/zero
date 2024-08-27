#pragma once

#include <base.h>

#define PROCESSOR_BSP BIT(63)

#define GDT_KERNEL_CS_IDX (1)
#define GDT_USER_CS_IDX (2)
#define GDT_TSS_IDX (3)

typedef struct __packed {
	uint32_t reserved0;
	uintptr_t rsp[3];
	uint64_t reserved1;
	uintptr_t ist[7];
	uint64_t reserved2;
	uint16_t reserved3;
	uint16_t iopb;
} tss_t;

typedef struct __packed {
	tss_t tss;
	uint64_t gdt[5];

	uint64_t attribute;
} processor_t;

void processor_init_self();