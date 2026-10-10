bits 64

%include "zero_syscall_numbers.inc"

section .text.production_member_debug_child
global production_debug_child_start
global production_debug_child_end

production_debug_child_start:
	mov eax, SYSCALL_DEBUG_WRITE
	lea rdi, [rel .marker]
	mov esi, .marker_end - .marker
	int 0x80
	cmp rax, -SYSCALL_EPERM
	jne .failed
	xor edi, edi
	jmp .exit
.failed:
	mov edi, 1
.exit:
	mov eax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
.marker:
	db 'zero: unauthorized child debug marker', 10
.marker_end:
production_debug_child_end:

section .note.GNU-stack noalloc noexec nowrite progbits