bits 64

%include "zero_syscall_numbers.inc"

section .text.production_init_start
global _start
extern init_main

_start:
	call init_main
	ud2

section .note.GNU-stack noalloc noexec nowrite progbits
