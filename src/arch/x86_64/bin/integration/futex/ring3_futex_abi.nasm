bits 64
org 0x400000

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE 0x7f000300
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL 0x7f000301
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT 0x7f000302
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE 0x7f000303
%define LOCAL_CAP_RIGHT_WAIT_BIND (1 << 36)
%define LOCAL_CAP_RIGHT_WAIT_CANCEL (1 << 37)
%define LOCAL_CAP_RIGHT_CLOSE (1 << 5)

start:
	lea rbp, [rsp - 64]
	mov dword [rbp], 7

	; Full-width expected, flags, reserved, alignment, and mismatch.
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov rdi, rbp
	mov rsi, 0x100000007
	xor rdx, rdx
	mov r10, -1
	xor r8, r8
	xor r9, r9
	int 0x80
	cmp rax, -22
	jne failed_1
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov rdi, rbp
	mov rsi, 7
	mov rdx, 1
	int 0x80
	cmp rax, -22
	jne failed_2
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov rdx, 0
	mov r9, 1
	int 0x80
	cmp rax, -22
	jne failed_3
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov r9, 0
	inc rdi
	int 0x80
	cmp rax, -22
	jne failed_4
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	dec rdi
	mov rsi, 8
	int 0x80
	cmp rax, -11
	jne failed_5

	; A matching value with an already expired absolute deadline times out.
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov rsi, 7
	xor r10, r10
	int 0x80
	cmp rax, -110
	jne failed_6

	; Wake validates full width and readable mapping even for count zero.
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE
	mov rdi, rbp
	xor rsi, rsi
	xor rdx, rdx
	int 0x80
	test rax, rax
	jnz failed_7
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE
	mov rsi, 0x100000000
	int 0x80
	cmp rax, -22
	jne failed_8
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE
	mov rsi, 0
	mov rdi, 0x10000
	int 0x80
	cmp rax, -14
	jne failed_9

	; Mismatch performs capability lookup but must not bind the token.
	lea rdi, [rbp + 16]
	mov dword [rdi], 32
	mov word [rdi + 4], 1
	mov word [rdi + 6], 0
	mov qword [rdi + 8], 0
	mov rax, LOCAL_CAP_RIGHT_WAIT_BIND | LOCAL_CAP_RIGHT_WAIT_CANCEL | LOCAL_CAP_RIGHT_CLOSE
	mov [rdi + 16], rax
	mov qword [rdi + 24], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE
	int 0x80
	test rax, rax
	js failed_10
	mov r8, rax
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov rdi, rbp
	mov rsi, 8
	xor rdx, rdx
	mov r10, -1
	xor r9, r9
	int 0x80
	cmp rax, -11
	jne failed_11
	mov rdi, r8
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL
	int 0x80
	test rax, rax
	jnz failed_12
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov rdi, rbp
	mov rsi, 7
	int 0x80
	cmp rax, -125
	jne failed_13

	xor rdi, rdi
	jmp exit
failed_1: mov rdi, 1
	jmp exit
failed_2: mov rdi, 2
	jmp exit
failed_3: mov rdi, 3
	jmp exit
failed_4: mov rdi, 4
	jmp exit
failed_5: mov rdi, 5
	jmp exit
failed_6: mov rdi, 6
	jmp exit
failed_7: mov rdi, 7
	jmp exit
failed_8: mov rdi, 8
	jmp exit
failed_9: mov rdi, 9
	jmp exit
failed_10: mov rdi, 10
	jmp exit
failed_11: mov rdi, 11
	jmp exit
failed_12: mov rdi, 12
	jmp exit
failed_13: mov rdi, 13
exit:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
