BITS 64

%define SYSCALL_THREAD_YIELD 1
%define SYSCALL_PROCESS_EXIT 3

start:
	; QEMU integration build may replace this yield with a test-only wait action.
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80

	; Return the wait operation result as the process status.
	mov rdi, rax
	mov rax, SYSCALL_PROCESS_EXIT
	int 0x80

.hang:
	hlt
	jmp .hang
