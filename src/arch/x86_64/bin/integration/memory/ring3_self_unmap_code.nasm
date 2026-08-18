bits 64
org 0x400000

%define LOCAL_SYSCALL_MEMORY_UNMAP 15
%define SELF_CODE_HANDLE 0x100000001

start:
	mov rax, LOCAL_SYSCALL_MEMORY_UNMAP
	mov rdi, SELF_CODE_HANDLE
	int 0x80
	; A successful syscall removed this saved RIP mapping. The kernel must
	; terminate the process before attempting to return here.
	ud2
