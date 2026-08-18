BITS 64

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE 0x7f000201
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE 0x7f000300
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL 0x7f000301
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE 0x7f000200
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT 0x7f000304
%define LOCAL_SYSCALL_CLOCK_MONOTONIC 38

%define LOCAL_CAP_RIGHT_CLOSE (1 << 5)
%define LOCAL_CAP_RIGHT_PROCESS_TERMINATE (1 << 19)
%define LOCAL_CAP_RIGHT_PROCESS_WAIT (1 << 38)
%define LOCAL_CAP_RIGHT_WAIT_BIND (1 << 36)
%define LOCAL_CAP_RIGHT_WAIT_CANCEL (1 << 37)

%define LOCAL_ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK 1
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED 2

start:
	and rsp, -16
	sub rsp, 256

	; Create an inert target from the test domain in capability slot 1.
	mov dword [rsp + 0], 64
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov rax, 0x100000001
	mov [rsp + 16], rax
	mov rax, LOCAL_CAP_RIGHT_PROCESS_TERMINATE | LOCAL_CAP_RIGHT_PROCESS_WAIT | LOCAL_CAP_RIGHT_CLOSE
	mov [rsp + 24], rax
	mov dword [rsp + 32], 0
	mov dword [rsp + 36], 0
	mov rax, 0x5754494154
	mov [rsp + 40], rax
	mov qword [rsp + 48], 1
	mov qword [rsp + 56], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE
	mov rdi, rsp
	int 0x80
	test rax, rax
	js failed
	mov r12, rax

	; NONBLOCK is level-triggered and reports an inert target as not ready.
	lea r13, [rsp + 128]
	mov dword [r13 + 0], 112
	mov word [r13 + 4], 1
	mov word [r13 + 6], LOCAL_ZERO_EXPERIMENTAL_WAIT_PROCESS_WAIT_NONBLOCK
	mov qword [r13 + 8], 0
	mov qword [r13 + 16], 0
	mov qword [r13 + 24], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT
	mov rdi, r12
	mov rsi, r13
	int 0x80
	cmp rax, -11
	jne failed

	; A finite deadline uses the formal deadline registration.
	mov rax, LOCAL_SYSCALL_CLOCK_MONOTONIC
	int 0x80
	add rax, 1000000
	mov word [r13 + 6], 0
	mov [r13 + 16], rax
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT
	mov rdi, r12
	mov rsi, r13
	int 0x80
	cmp rax, -110
	jne failed

	; A pre-canceled one-shot token must terminate the same formal wait path.
	mov dword [rsp + 64], 32
	mov word [rsp + 68], 1
	mov word [rsp + 70], 0
	mov qword [rsp + 72], 0
	mov rax, LOCAL_CAP_RIGHT_WAIT_BIND | LOCAL_CAP_RIGHT_WAIT_CANCEL | LOCAL_CAP_RIGHT_CLOSE
	mov [rsp + 80], rax
	mov dword [rsp + 88], 0
	mov dword [rsp + 92], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE
	lea rdi, [rsp + 64]
	int 0x80
	test rax, rax
	js failed
	mov r14, rax
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz failed
	mov qword [r13 + 16], -1
	mov [r13 + 24], r14
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT
	mov rdi, r12
	mov rsi, r13
	int 0x80
	cmp rax, -125
	jne failed

	; External terminate freezes the stable record; repeated waits are identical.
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE
	mov rdi, r12
	mov rsi, 73
	int 0x80
	test rax, rax
	jnz failed
	mov word [r13 + 6], 0
	mov qword [r13 + 16], -1
	mov qword [r13 + 24], 0
.wait_dead:
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT
	mov rdi, r12
	mov rsi, r13
	int 0x80
	cmp rax, 0
	jne failed
	cmp word [r13 + 38], LOCAL_ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED
	jne failed
	cmp qword [r13 + 48], 73
	jne failed
	mov r15, [r13 + 56]
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT
	mov rdi, r12
	mov rsi, r13
	int 0x80
	test rax, rax
	jnz failed
	cmp [r13 + 56], r15
	jne failed
	xor edi, edi
	jmp exit

failed:
	mov edi, 97
exit:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	hlt
