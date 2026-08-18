bits 64
org 0x400000

%define LOCAL_SYSCALL_THREAD_EXIT 2
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT 0x7f000302
%define FUTEX_PAGE 0x600000

start:
	mov eax, 1
	lock xadd dword [FUTEX_PAGE + 4], eax
	mov ebx, eax

	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov rdi, FUTEX_PAGE
	mov rsi, 1
	xor rdx, rdx
	mov r10, -1
	xor r8, r8
	xor r9, r9
	int 0x80
	mov [FUTEX_PAGE + 16 + rbx * 4], eax

	mov eax, 1
	lock xadd dword [FUTEX_PAGE + 8], eax
	mov [FUTEX_PAGE + 32 + rax * 4], ebx

	mov rax, LOCAL_SYSCALL_THREAD_EXIT
	int 0x80
	ud2
