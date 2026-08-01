bits 64

%define SYSCALL_PROCESS_EXIT 3
%define SYSCALL_SYNTHETIC_DEVICE_WAIT 46
%define RESOURCE_HANDLE 0x100000002
%define WAIT_TOKEN_HANDLE 0x100000003

org 0x400000

start:
	sub rsp, 48
	mov dword [rsp], 48
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov rax, -1
	mov [rsp + 16], rax
	mov rax, WAIT_TOKEN_HANDLE
	mov [rsp + 24], rax
	mov qword [rsp + 32], 0
	mov qword [rsp + 40], 0
	mov rax, SYSCALL_SYNTHETIC_DEVICE_WAIT
	mov rdi, RESOURCE_HANDLE
	mov rsi, rsp
	int 0x80
	add rsp, 48
	mov rdi, rax
	mov rax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
