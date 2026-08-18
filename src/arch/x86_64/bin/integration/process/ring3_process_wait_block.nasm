BITS 64

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT 0x7f000304

start:
	and rsp, -16
	sub rsp, 128
	mov dword [rsp + 0], 112
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT
	; rdi is the process handle supplied by the integration harness.
	mov rsi, rsp
	int 0x80
	mov rdi, rax
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	hlt
