bits 64

%include "zero_syscall_numbers.inc"

; Playground root image entry.
;
; The kernel boot path hands this image the same fixed launch description the
; production init receives: initial_argument0 = bootstrap block vaddr,
; initial_argument1 = block size.  We deliberately do not touch rdi/rsi before
; the call so those two arguments reach playground_main unchanged.
;
; This image is only selected when PLAYGROUND=1; the production init image is
; untouched and remains the default occupant of the root image slot.

section .text.production_init_start
global _start
extern playground_main

_start:
	call playground_main
	ud2

section .note.GNU-stack noalloc noexec nowrite progbits
