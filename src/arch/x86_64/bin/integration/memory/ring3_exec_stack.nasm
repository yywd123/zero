bits 64

%include "zero_syscall_numbers.inc"
org 0x400000

start:
	sub rsp, 16
	mov byte [rsp], 0xc3
	call rsp

	mov rax, SYSCALL_PROCESS_EXIT
	mov rdi, 1
	int 0x80
	ud2
