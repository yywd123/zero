BITS 64

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_SYSCALL_LEGACY_PROCESS_INSPECT 22
%define LOCAL_SYSCALL_CLOCK_MONOTONIC 38
%define LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT 0x7f000202

%define PROCESS_STATE_ACTIVE 2
%define AUDIT_COOKIE 0x434f4d4d4f4e4142

start:
	and rsp, -16
	sub rsp, 80
	mov r12, rdi
	mov r13, rsi

	; The public clock is non-negative and monotonic across calls.
	mov rax, LOCAL_SYSCALL_CLOCK_MONOTONIC
	int 0x80
	test rax, rax
	js failed
	mov r14, rax
	mov rax, LOCAL_SYSCALL_CLOCK_MONOTONIC
	int 0x80
	cmp rax, r14
	jl failed

	; Retired scalar construction dispatch remains an ENOSYS tombstone.
	mov rax, LOCAL_SYSCALL_LEGACY_PROCESS_INSPECT
	mov rdi, r12
	int 0x80
	cmp rax, -38
	jne failed

	call init_descriptor
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT
	mov rdi, r12
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz failed
	cmp dword [rsp + 16], PROCESS_STATE_ACTIVE
	jne failed
	cmp qword [rsp + 24], 0
	je failed
	mov rax, AUDIT_COOKIE
	cmp [rsp + 32], rax
	jne failed

	; A copyout fault has no consumptive effect; the same query can retry.
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT
	mov rdi, r12
	lea rsi, [rel readonly_descriptor]
	int 0x80
	cmp rax, -14
	jne failed
	call init_descriptor
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT
	mov rdi, r12
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz failed

	; Alignment, version, reserved fields, and authority are strict.
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT
	mov rdi, r12
	lea rsi, [rsp + 1]
	int 0x80
	cmp rax, -22
	jne failed
	call init_descriptor
	mov word [rsp + 4], 2
	call inspect_expect_eprotonosupport
	call init_descriptor
	mov qword [rsp + 40], 1
	call inspect_expect_einval
	call init_descriptor
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT
	mov rdi, r13
	mov rsi, rsp
	int 0x80
	cmp rax, -1
	jne failed

	xor edi, edi
	jmp exit

init_descriptor:
	mov dword [rsp + 8], 64
	mov word [rsp + 12], 1
	mov word [rsp + 14], 0
	mov qword [rsp + 16], 0
	mov qword [rsp + 24], 0
	mov qword [rsp + 32], 0
	mov qword [rsp + 40], 0
	mov qword [rsp + 48], 0
	mov qword [rsp + 56], 0
	mov qword [rsp + 64], 0
	ret

inspect_expect_eprotonosupport:
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT
	mov rdi, r12
	lea rsi, [rsp + 8]
	int 0x80
	cmp rax, -93
	jne failed
	ret

inspect_expect_einval:
	mov rax, LOCAL_ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT
	mov rdi, r12
	lea rsi, [rsp + 8]
	int 0x80
	cmp rax, -22
	jne failed
	ret

failed:
	mov edi, 98
exit:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	hlt

align 8
readonly_descriptor:
	dd 64
	dw 1
	dw 0
	dq 0
	dq 0
	dq 0
	dq 0
	dq 0
	dq 0
	dq 0
