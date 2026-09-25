bits 64

%include "zero_syscall_numbers.inc"
org 0x400000

start:
	mov rbx, 0xffff800000000000
	mov rax, [rbx]

	mov rax, SYSCALL_PROCESS_EXIT
	mov rdi, 1
	int 0x80
	ud2
