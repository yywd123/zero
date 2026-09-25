BITS 64

%include "zero_syscall_numbers.inc"


start:
	mov rax, 0x1122334455667788
	cmp rdi, rax
	jne failed
	mov rax, 0x8877665544332211
	cmp rsi, rax
	jne failed
	mov rbx, [fs:0]
	mov rcx, 0xa5a55a5adeadbeef
	cmp rbx, rcx
	jne failed
	mov rax, SYSCALL_THREAD_YIELD
	int 0x80
	mov rbx, [fs:0]
	cmp rbx, rcx
	jne failed
	xor edi, edi
	jmp exit

failed:
	mov edi, 91
exit:
	mov rax, SYSCALL_PROCESS_EXIT
	int 0x80
	hlt
