bits 64

%include "zero_syscall_numbers.inc"
org 0x400000

%define QEMU_SYSCALL_ABI_PROBE 0x7ffffffe
%define QEMU_SYSCALL_ABI_PROBE_RESULT 0x5a17c0de

start:
	; 专用integration消费者核int80 frame，不建立公共syscall承诺。
	mov rbx, 0x11111111
	mov rbp, 0x22222222
	mov r12, 0x33333333
	mov r13, 0x44444444
	mov r14, 0x55555555
	mov r15, 0x66666666
	mov rax, QEMU_SYSCALL_ABI_PROBE
	mov rdi, 0x1111111111111111
	mov rsi, 0x2222222222222222
	mov rdx, 0x3333333333333333
	mov r10, 0x4444444444444444
	mov r8, 0x5555555555555555
	mov r9, 0x6666666666666666
	int 0x80
	cmp rax, QEMU_SYSCALL_ABI_PROBE_RESULT
	jne failed
	cmp rbx, 0x11111111
	jne failed
	cmp rbp, 0x22222222
	jne failed
	cmp r12, 0x33333333
	jne failed
	cmp r13, 0x44444444
	jne failed
	cmp r14, 0x55555555
	jne failed
	cmp r15, 0x66666666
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
