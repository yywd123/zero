#pragma once

#define MC_0_USE_LA57_BITOFF (0)
#define MC_0_USE_LA57 BIT(MC_0_USE_LA57_BITOFF)
#define MC_0_PDPE1GB_BITOFF (1)
#define MC_0_PDPE1GB BIT(MC_0_PDPE1GB_BITOFF)

#ifndef __ASSEMBLER__

typedef struct {
	uint64_t config0;
	uintptr_t vmem_higher_half_mask;
	uint8_t physical_address_bits;
} machine_conf_t;

extern machine_conf_t g_machine_conf;

#endif
