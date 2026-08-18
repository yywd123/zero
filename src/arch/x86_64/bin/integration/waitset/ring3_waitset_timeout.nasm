BITS 64
ORG 0x400000

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_SYSCALL_CAP_CLOSE 4
%define LOCAL_SYSCALL_CLOCK_MONOTONIC 38
%define WAITSET_CREATE 0x7f000305
%define WAITSET_ADD 0x7f000306
%define WAITSET_WAIT 0x7f000308
%define WAITSET_RIGHT_CONTROL (1 << 7)
%define WAITSET_RIGHT_WAIT (1 << 8)
%define LOCAL_CAP_RIGHT_CLOSE (1 << 5)
%define ENDPOINT_READABLE 1

start:
	and rsp, -16
	sub rsp, 256
	mov r12, rdi

	; create waitset
	mov dword [rsp + 0], 48
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov dword [rsp + 16], 1
	mov dword [rsp + 20], 0
	mov qword [rsp + 24], WAITSET_RIGHT_CONTROL | WAITSET_RIGHT_WAIT | LOCAL_CAP_RIGHT_CLOSE
	mov dword [rsp + 32], 0
	mov dword [rsp + 36], 0
	mov rax, 0x100000001
	mov [rsp + 40], rax
	mov rax, WAITSET_CREATE
	mov rdi, rsp
	int 0x80
	test rax, rax
	js failed
	mov r13, rax

	; register empty endpoint
	lea r14, [rsp + 64]
	mov dword [r14 + 0], 64
	mov word [r14 + 4], 1
	mov word [r14 + 6], 0
	mov qword [r14 + 8], 0
	mov qword [r14 + 16], 33
	mov [r14 + 24], r12
	mov word [r14 + 32], ENDPOINT_READABLE
	mov word [r14 + 34], 0
	mov dword [r14 + 36], 0
	mov word [r14 + 40], 0
	mov word [r14 + 42], 0
	mov dword [r14 + 44], 0
	mov qword [r14 + 48], 0
	mov qword [r14 + 56], 0
	mov rax, WAITSET_ADD
	mov rdi, r13
	mov rsi, r14
	int 0x80
	test rax, rax
	jnz failed

	; absolute deadline 20ms in the future
	mov rax, LOCAL_SYSCALL_CLOCK_MONOTONIC
	int 0x80
	add rax, 20000000
	lea r14, [rsp + 128]
	mov dword [r14 + 0], 64
	mov word [r14 + 4], 1
	mov word [r14 + 6], 0
	mov qword [r14 + 8], 0
	mov [r14 + 16], rax
	mov qword [r14 + 24], 0
	lea rax, [rsp + 208]
	mov [r14 + 32], rax
	mov dword [r14 + 40], 1
	mov dword [r14 + 44], 0
	mov dword [r14 + 48], 0
	mov dword [r14 + 52], 0
	mov qword [r14 + 56], 0
	mov rax, WAITSET_WAIT
	mov rdi, r13
	mov rsi, r14
	int 0x80
	cmp rax, -110
	jne failed

	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed
	xor edi, edi
	jmp exit

failed:
	mov edi, 108
exit:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	hlt
