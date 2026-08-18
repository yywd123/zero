bits 64
org 0x400000

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT 0x7f000302
%define FUTEX_PAGE 0x600000
%define RESULT_PAGE 0x610000

start:
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT
	mov rdi, FUTEX_PAGE
	mov rsi, 1
	xor rdx, rdx
	mov r10, -1
	xor r8, r8
	xor r9, r9
	int 0x80

	mov [RESULT_PAGE], rax
	mov qword [RESULT_PAGE + 8], 1
.wait_release:
	cmp qword [RESULT_PAGE + 16], 0
	jne .exit
	pause
	jmp .wait_release

.exit:
	mov rdi, [RESULT_PAGE]
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
