bits 64

section .text.production_init_start
global _start
global production_debug_child_start
global production_debug_child_end
extern init_main

_start:
	call init_main
	ud2

production_debug_child_start:
	mov eax, 0
	lea rdi, [rel .marker]
	mov esi, .marker_end - .marker
	int 0x80
	cmp rax, -1
	jne .failed
	xor edi, edi
	jmp .exit
.failed:
	mov edi, 1
.exit:
	mov eax, 3
	int 0x80
	ud2
.marker:
	db 'zero: unauthorized child debug marker', 10
.marker_end:
production_debug_child_end:

section .note.GNU-stack noalloc noexec nowrite progbits
