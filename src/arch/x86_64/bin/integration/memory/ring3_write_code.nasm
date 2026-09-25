bits 64

%include "zero_syscall_numbers.inc"
org 0x400000

start:
	mov byte [0x400000], 0x90

	mov rax, SYSCALL_PROCESS_EXIT
	mov rdi, 1
	int 0x80
	ud2
