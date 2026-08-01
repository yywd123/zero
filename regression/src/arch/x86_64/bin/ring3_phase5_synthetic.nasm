bits 64

section .text.production_init_start
global _start
global integration_synthetic_driver_start
global integration_synthetic_driver_end
extern integration_phase5_synthetic_main

_start:
	and rsp, -16
	call integration_phase5_synthetic_main
	ud2

align 16
integration_synthetic_driver_start:
incbin SYNTHETIC_DRIVER_V1_BIN
integration_synthetic_driver_end:

section .note.GNU-stack noalloc noexec nowrite progbits
