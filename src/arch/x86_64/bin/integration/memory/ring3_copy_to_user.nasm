bits 64

%include "zero_syscall_numbers.inc"
org 0x400000

%define QEMU_COPY_TO_USER_PROBE 0x7ffffffd
%define PROBE_VALUE 0xa5

start:
	lea rdi, [rsp - 1]
	mov byte [rdi], 0
	mov rax, QEMU_COPY_TO_USER_PROBE
	int 0x80
	test rax, rax
	jnz failed
	cmp byte [rsp - 1], PROBE_VALUE
	jne failed

	mov rax, QEMU_COPY_TO_USER_PROBE
	mov rdi, 0x500000
	int 0x80
	cmp rax, -SYSCALL_EFAULT
	jne failed

	mov rax, QEMU_COPY_TO_USER_PROBE
	mov rdi, 0x400000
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
