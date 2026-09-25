bits 64

%include "zero_syscall_numbers.inc"
org 0x400000

%define MEMORY_PROT_READ 1
%define SELF_STACK_HANDLE 0x100000002

start:
	mov rax, SYSCALL_MEMORY_PROTECT
	mov rdi, SELF_STACK_HANDLE
	mov rsi, MEMORY_PROT_READ
	int 0x80
	; The saved RSP is now on a non-writable mapping. The kernel must
	; terminate the process before attempting to return here.
	ud2
