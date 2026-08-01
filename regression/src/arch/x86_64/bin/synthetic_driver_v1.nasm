bits 64

section .text.production_init_start
global _start
extern synthetic_driver_v1_main

_start:
	and rsp, -16
	call synthetic_driver_v1_main
	ud2
