BITS 64
ORG 0x400000

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_SYSCALL_CAP_CLOSE 4
%define WAITSET_ADD 0x7f000306
%define WAITSET_DELETE 0x7f000307
%define WAITSET_WAIT 0x7f000308
%define WAITSET_RIGHT_CONTROL (1 << 7)
%define WAITSET_RIGHT_WAIT (1 << 8)
%define LOCAL_CAP_RIGHT_CLOSE (1 << 5)
%define ENDPOINT_READABLE 1

start:
	and rsp, -16
	sub rsp, 256
	mov r12, rdi
	mov r13, rsi
	mov r14, rdx
	mov r15, rcx

	; Register the endpoint as readable.
	lea rbx, [rsp + 64]
	mov dword [rbx + 0], 64
	mov word [rbx + 4], 1
	mov word [rbx + 6], 0
	mov qword [rbx + 8], 0
	mov qword [rbx + 16], 44
	mov [rbx + 24], r12
	mov word [rbx + 32], ENDPOINT_READABLE
	mov word [rbx + 34], 0
	mov dword [rbx + 36], 0
	mov word [rbx + 40], 0
	mov word [rbx + 42], 0
	mov dword [rbx + 44], 0
	mov qword [rbx + 48], 0
	mov qword [rbx + 56], 0
	mov rax, WAITSET_ADD
	mov rdi, r15
	mov rsi, rbx
	int 0x80
	test rax, rax
	jnz failed_close

	; Block indefinitely, optionally associated with the supplied wait token.
	lea rbx, [rsp + 128]
	mov dword [rbx + 0], 64
	mov word [rbx + 4], 1
	mov word [rbx + 6], 0
	mov qword [rbx + 8], 0
	mov qword [rbx + 16], -1
	mov [rbx + 24], r13
	lea rax, [rsp + 208]
	mov [rbx + 32], rax
	mov dword [rbx + 40], 1
	mov dword [rbx + 44], 0
	mov dword [rbx + 48], 0
	mov dword [rbx + 52], 0
	mov qword [rbx + 56], 0
	mov rax, WAITSET_WAIT
	mov rdi, r15
	mov rsi, rbx
	int 0x80
	cmp rax, r14
	jne failed_close

	mov rax, WAITSET_DELETE
	mov rdi, r15
	mov rsi, 44
	int 0x80
	test rax, rax
	jnz failed_close

	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r15
	int 0x80
	test rax, rax
	jnz failed
	xor edi, edi
	jmp exit

failed_close:
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r15
	int 0x80
failed:
	mov edi, 109
exit:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	hlt
