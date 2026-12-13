bits 64

%include "zero_syscall_numbers.inc"

section .text.root_start
global _start
extern reference_root_main

_start:
	call reference_root_main
	ud2

section .note.GNU-stack noalloc noexec nowrite progbits
