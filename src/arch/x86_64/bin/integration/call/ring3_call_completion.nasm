BITS 64
ORG 0x400000

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_SYSCALL_CAP_CLOSE 4
%define LOCAL_SYSCALL_CLOCK_MONOTONIC 38
%define CALL_SUBMIT 0x7f000600
%define CALL_RECEIVE 0x7f000601
%define CALL_REPLY 0x7f000602
%define COMPLETION_READ 0x7f000603
%define CALL_CANCEL 0x7f000604

start:
	and rsp, -16
	sub rsp, 512
	mov r12, rdi

	; submit descriptor and inline request
	mov dword [rsp + 0], 72
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0x11223344
	mov dword [rsp + 32], 0x55
	mov dword [rsp + 36], 0
	mov dword [rsp + 40], 4
	mov dword [rsp + 44], 64
	mov qword [rsp + 48], 0
	mov qword [rsp + 56], 0
	mov dword [rsp + 64], 0x6c6c6163
	mov rax, CALL_SUBMIT
	mov rdi, r12
	mov rsi, rsp
	int 0x80
	test rax, rax
	js failed
	mov r13, rax

	; pending completion read must return -EAGAIN
	lea r14, [rsp + 80]
	mov dword [r14 + 0], 72
	mov word [r14 + 4], 1
	mov word [r14 + 6], 0
	mov qword [r14 + 8], 0
	mov dword [r14 + 16], 4
	mov dword [r14 + 20], 64
	mov qword [r14 + 48], 0
	mov qword [r14 + 56], 0
	mov rax, COMPLETION_READ
	mov rdi, r13
	mov rsi, r14
	int 0x80
	cmp rax, -11
	jne failed

	; a fitting receive into read-only image memory must not dequeue the request
	mov rax, CALL_RECEIVE
	mov rdi, r12
	mov rsi, receive_read_only
	int 0x80
	cmp rax, -14
	jne failed

	; receive through a descriptor spanning two writable stack pages
	mov r15, rsp
	and r15, -4096
	sub r15, 32
	mov dword [r15 + 0], 72
	mov word [r15 + 4], 1
	mov word [r15 + 6], 0
	mov qword [r15 + 8], 0
	mov dword [r15 + 16], 4
	mov dword [r15 + 20], 64
	mov qword [r15 + 56], 0
	mov rax, CALL_RECEIVE
	mov rdi, r12
	mov rsi, r15
	int 0x80
	test rax, rax
	jnz failed
	cmp qword [r15 + 24], 0x11223344
	jne failed
	cmp dword [r15 + 40], 0x55
	jne failed
	cmp dword [r15 + 48], 4
	jne failed
	cmp dword [r15 + 64], 0x6c6c6163
	jne failed
	mov rbx, [r15 + 32]

	; reply descriptor and inline reply
	lea r15, [rsp + 240]
	mov dword [r15 + 0], 56
	mov word [r15 + 4], 1
	mov word [r15 + 6], 0
	mov qword [r15 + 8], 0
	mov qword [r15 + 16], 77
	mov dword [r15 + 24], 2
	mov dword [r15 + 28], 48
	mov qword [r15 + 32], 0
	mov qword [r15 + 40], 0
	mov word [r15 + 48], 0x6b6f
	; descriptor copy fault must not consume the reply authority
	mov rax, CALL_REPLY
	mov rdi, rbx
	xor esi, esi
	int 0x80
	cmp rax, -14
	jne failed
	mov rax, CALL_REPLY
	mov rdi, rbx
	mov rsi, r15
	int 0x80
	test rax, rax
	jnz failed

	; completion result is immutable and repeatable
	lea r14, [rsp + 320]
	mov dword [r14 + 0], 72
	mov word [r14 + 4], 1
	mov word [r14 + 6], 0
	mov qword [r14 + 8], 0
	mov dword [r14 + 16], 2
	mov dword [r14 + 20], 64
	mov qword [r14 + 48], 0
	mov qword [r14 + 56], 0
	; completion copyout to the read-only image must leave the record readable
	mov rax, COMPLETION_READ
	mov rdi, r13
	mov rsi, completion_readonly
	int 0x80
	cmp rax, -14
	jne failed
	mov rax, COMPLETION_READ
	mov rdi, r13
	mov rsi, r14
	int 0x80
	test rax, rax
	jnz failed
	cmp dword [r14 + 24], 1
	jne failed
	cmp dword [r14 + 28], 0
	jne failed
	cmp qword [r14 + 32], 77
	jne failed
	cmp dword [r14 + 40], 2
	jne failed
	cmp word [r14 + 64], 0x6b6f
	jne failed
	mov rax, COMPLETION_READ
	mov rdi, r13
	mov rsi, r14
	int 0x80
	test rax, rax
	jnz failed

	; cancel after reply must lose
	mov rax, CALL_CANCEL
	mov rdi, r13
	int 0x80
	cmp rax, -114
	jne failed
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed

	; finite deadline produces TIMED_OUT through the public completion record
	mov rax, LOCAL_SYSCALL_CLOCK_MONOTONIC
	int 0x80
	add rax, 20000000
	mov [rsp + 16], rax
	mov qword [rsp + 24], 0x55667788
	mov dword [rsp + 32], 0x66
	mov rax, CALL_SUBMIT
	mov rdi, r12
	mov rsi, rsp
	int 0x80
	test rax, rax
	js failed
	mov r13, rax
.wait_timeout:
	mov rax, COMPLETION_READ
	mov rdi, r13
	mov rsi, r14
	int 0x80
	cmp rax, -11
	je .wait_timeout
	test rax, rax
	jnz failed
	cmp dword [r14 + 24], 3
	jne failed
	cmp dword [r14 + 28], -110
	jne failed
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed

	; explicit cancel is a distinct immutable terminal
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0x99
	mov dword [rsp + 32], 0x77
	mov rax, CALL_SUBMIT
	mov rdi, r12
	mov rsi, rsp
	int 0x80
	test rax, rax
	js failed
	mov r13, rax
	mov rax, CALL_CANCEL
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed
	mov rax, COMPLETION_READ
	mov rdi, r13
	mov rsi, r14
	int 0x80
	test rax, rax
	jnz failed
	cmp dword [r14 + 24], 2
	jne failed
	cmp dword [r14 + 28], -125
	jne failed
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	test rax, rax
	jnz failed
	xor edi, edi
	jmp exit

failed:
	mov edi, 107
exit:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	hlt

align 8
receive_read_only:
	dd 72
	dw 1
	dw 0
	dq 0
	dd 4
	dd 64
	dq 0
	dq 0
	dd 0
	dd 0
	dd 0
	dd 0
	dq 0
	dd 0

align 8
completion_readonly:
	dd 72
	dw 1, 0
	dq 0
	dd 2, 64
	dd 0, 0
	dq 0
	dd 0, 0
	dq 0, 0
	dw 0
