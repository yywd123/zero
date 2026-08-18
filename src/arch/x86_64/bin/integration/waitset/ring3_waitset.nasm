BITS 64
ORG 0x400000

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_SYSCALL_CAP_CLOSE 4
%define WAITSET_CREATE 0x7f000305
%define WAITSET_ADD 0x7f000306
%define WAITSET_DELETE 0x7f000307
%define WAITSET_WAIT 0x7f000308
%define WAITSET_RIGHT_CONTROL (1 << 7)
%define WAITSET_RIGHT_WAIT (1 << 8)
%define LOCAL_CAP_RIGHT_CLOSE (1 << 5)
%define WAITSET_NONBLOCK 1
%define ENDPOINT_READABLE 1
%define PROCESS_EXITED 3

start:
	and rsp, -16
	sub rsp, 4608
	mov r12, rdi
	mov r13, rsi

	; create descriptor at +0, resource domain is deterministic slot 1
	mov dword [rsp + 0], 48
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov dword [rsp + 16], 2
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
	mov r14, rax

	; endpoint readable registration at +64
	lea r15, [rsp + 64]
	mov dword [r15 + 0], 64
	mov word [r15 + 4], 1
	mov word [r15 + 6], 0
	mov qword [r15 + 8], 0
	mov qword [r15 + 16], 11
	mov [r15 + 24], r12
	mov word [r15 + 32], ENDPOINT_READABLE
	mov word [r15 + 34], 0
	mov dword [r15 + 36], 0
	mov word [r15 + 40], 0
	mov word [r15 + 42], 0
	mov dword [r15 + 44], 0
	mov qword [r15 + 48], 0
	mov qword [r15 + 56], 0
	mov rax, WAITSET_ADD
	mov rdi, r14
	mov rsi, r15
	int 0x80
	test rax, rax
	jnz failed

	; process exited registration at +128
	lea r15, [rsp + 128]
	mov dword [r15 + 0], 64
	mov word [r15 + 4], 1
	mov word [r15 + 6], 0
	mov qword [r15 + 8], 0
	mov qword [r15 + 16], 22
	mov [r15 + 24], r13
	mov word [r15 + 32], PROCESS_EXITED
	mov word [r15 + 34], 0
	mov dword [r15 + 36], 0
	mov word [r15 + 40], 0
	mov word [r15 + 42], 0
	mov dword [r15 + 44], 0
	mov qword [r15 + 48], 0
	mov qword [r15 + 56], 0
	mov rax, WAITSET_ADD
	mov rdi, r14
	mov rsi, r15
	int 0x80
	test rax, rax
	jnz failed

	; Keep descriptor and records separated by a full unmapped-by-contract gap.
	; The kernel must validate both ranges under one writer reservation.
	lea r15, [rsp + 192]
	mov dword [r15 + 0], 64
	mov word [r15 + 4], 1
	mov word [r15 + 6], WAITSET_NONBLOCK
	mov qword [r15 + 8], 0
	mov qword [r15 + 16], 0
	mov qword [r15 + 24], 0
	lea rax, [rsp + 4352]
	mov [r15 + 32], rax
	mov dword [r15 + 40], 2
	mov dword [r15 + 44], 0
	mov dword [r15 + 48], 0
	mov dword [r15 + 52], 0
	mov qword [r15 + 56], 0
	mov rax, WAITSET_WAIT
	mov rdi, r14
	mov rsi, r15
	int 0x80
	test rax, rax
	jnz failed
	cmp dword [r15 + 44], 2
	jne failed
	cmp dword [r15 + 48], 0
	jne failed
	mov rax, [rsp + 4352]
	mov rdx, [rsp + 4368]
	cmp rax, 11
	je .first_endpoint
	cmp rax, 22
	jne failed
	cmp rdx, 11
	jne failed
	jmp .delete
.first_endpoint:
	cmp rdx, 22
	jne failed

.delete:
	mov rax, WAITSET_DELETE
	mov rdi, r14
	mov rsi, 11
	int 0x80
	test rax, rax
	jnz failed
	mov rax, WAITSET_DELETE
	mov rdi, r14
	mov rsi, 22
	int 0x80
	test rax, rax
	jnz failed
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz failed
	xor edi, edi
	jmp exit

failed:
	mov edi, 106
exit:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	hlt
