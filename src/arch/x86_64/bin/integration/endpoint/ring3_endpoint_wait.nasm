bits 64
org 0x400000

%define LOCAL_SYSCALL_THREAD_EXIT 2
%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND 0x7f000501
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE 0x7f000502

%define ENDPOINT_WAIT 1
%define CONTROL 0x600000

start:
	mov eax, [CONTROL + 24]
	cmp eax, 2
	je send_wait
	cmp eax, 3
	je receive_retry

	lea rbp, [rsp - 128]
	call init_receive
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, [CONTROL]
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz exit_status
	cmp dword [rbp + 72], 4
	jne bad_payload
	cmp dword [rbp + 88], 0x656b6177
	jne bad_payload
	jmp exit_status

send_wait:
	lea rbp, [rsp - 96]
	mov dword [rbp], 88
	mov word [rbp + 4], 1
	mov word [rbp + 6], ENDPOINT_WAIT
	mov qword [rbp + 8], 0
	mov rax, [CONTROL + 8]
	mov [rbp + 16], rax
	mov rax, [CONTROL + 16]
	mov [rbp + 24], rax
	mov qword [rbp + 32], 0x1234
	mov qword [rbp + 40], 0x5678
	mov dword [rbp + 48], 9
	mov dword [rbp + 52], 0
	mov dword [rbp + 56], 4
	mov word [rbp + 60], 0
	mov word [rbp + 62], 0
	mov dword [rbp + 64], 0
	mov dword [rbp + 68], 80
	mov qword [rbp + 72], 0
	mov dword [rbp + 80], 0x656b6177
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, [CONTROL]
	mov rsi, rbp
	int 0x80
	jmp exit_status

receive_retry:
	lea rbp, [rsp - 128]
	call init_receive
	mov dword [rbp + 32], 1
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, [CONTROL]
	mov rsi, rbp
	int 0x80
	cmp rax, -90
	jne retry_failed
	cmp dword [rbp + 72], 4
	jne retry_failed
	cmp dword [rbp + 80], 92
	jne retry_failed

	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, [CONTROL]
	mov rsi, receive_read_only
	int 0x80
	cmp rax, -14
	jne copyout_failed

	call init_receive
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, [CONTROL]
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz exit_status
	cmp dword [rbp + 72], 4
	jne bad_payload
	cmp dword [rbp + 88], 0x656b6177
	jne bad_payload
	jmp exit_status

init_receive:
	mov dword [rbp], 96
	mov word [rbp + 4], 1
	mov word [rbp + 6], ENDPOINT_WAIT
	mov qword [rbp + 8], 0
	mov rax, [CONTROL + 8]
	mov [rbp + 16], rax
	mov rax, [CONTROL + 16]
	mov [rbp + 24], rax
	mov dword [rbp + 32], 8
	mov word [rbp + 36], 0
	mov word [rbp + 38], 0
	mov dword [rbp + 40], 0
	mov dword [rbp + 44], 88
	mov qword [rbp + 48], 0
	mov qword [rbp + 56], 0
	mov dword [rbp + 64], 0
	mov dword [rbp + 68], 0
	mov dword [rbp + 72], 0
	mov dword [rbp + 76], 0
	mov dword [rbp + 80], 0
	mov dword [rbp + 84], 0
	ret

retry_failed:
	mov rax, 101
	jmp exit_status
copyout_failed:
	mov rax, 102
	jmp exit_status
bad_payload:
	mov rax, 103

exit_status:
	mov rdi, rax
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	ud2

align 8
receive_read_only:
	dd 96
	dw 1
	dw 0
	dq 0
	dq 0
	dq 0
	dd 8
	dw 0
	dw 0
	dd 0
	dd 88
	dq 0
	dq 0
	dd 0
	dd 0
	dd 0
	dw 0
	dw 0
	dd 0
	dd 0
	dq 0
