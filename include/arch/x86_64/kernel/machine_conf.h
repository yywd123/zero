#pragma once

//	!!该地址为物理地址!!
#define MACHINE_CONF_ADDR (0x7700)
#define MACHINE_CONF_MAX_SIZE (0x100)

#define MC_0_USE_LA57 BIT(0)	//  于src/arch/x86_64/boot/efi_entry.S设置

#ifndef __ASSEMBLER__

typedef struct {
	uint64_t config0;	 //  MC_0_**
} machine_conf_t;

static_assert(sizeof(machine_conf_t) <= MACHINE_CONF_MAX_SIZE);

#endif