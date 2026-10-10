bits 64

%include "zero_syscall_numbers.inc"
org 0x400000

start:
	; 既有supervisor factory授予debug权限；输入地址不在本guest映射中。
	mov rax, SYSCALL_DEBUG_WRITE
	mov rdi, 0x500000
	mov rsi, 1
	int 0x80
	cmp rax, -SYSCALL_EFAULT
	jne failed
	mov rax, SYSCALL_PROCESS_EXIT
	xor rdi, rdi
	int 0x80
	ud2

failed:
	mov rax, SYSCALL_PROCESS_EXIT
	mov rdi, 1
	int 0x80
	ud2
