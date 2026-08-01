#pragma once

#define kmeta_get_image_base()                                                 \
	({                                                                           \
		uintptr_t addr = BAD_ADDR;                                                 \
		asm("lea __image_base(%%rip), %0" : "=r"(addr));                           \
		addr;                                                                      \
	})
