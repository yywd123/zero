bits 64

section .text.production_init_start
global _start
global production_debug_child_start
global production_debug_child_end
global production_registry_child_start
global production_registry_child_end
extern init_main

_start:
	call init_main
	ud2

production_debug_child_start:
	mov eax, 0
	lea rdi, [rel .marker]
	mov esi, .marker_end - .marker
	int 0x80
	cmp rax, -1
	jne .failed
	xor edi, edi
	jmp .exit
.failed:
	mov edi, 1
.exit:
	mov eax, 3
	int 0x80
	ud2
.marker:
	db 'zero: unauthorized child debug marker', 10
.marker_end:
production_debug_child_end:

production_registry_child_start:
	%define CHILD_SYSCALL_YIELD 1
	%define CHILD_SYSCALL_EXIT 3
	%define CHILD_SYSCALL_SEND 27
	%define CHILD_SYSCALL_RECEIVE 28
	%define CHILD_WAIT 1
	%define CHILD_MAGIC 0x5a524342
	%define REGISTRY_MAGIC 0x5a524547

	cmp dword [rdi], CHILD_MAGIC
	jne .registry_bad
	cmp word [rdi + 4], 1
	jne .registry_bad
	movzx r12d, word [rdi + 6]
	mov r13, [rdi + 8]
	mov r14, [rdi + 16]
	mov r15, [rdi + 24]
	mov rbx, [rdi + 32]
	mov r10, [rdi + 40]
	mov r11, [rdi + 48]
	mov r9, [rdi + 56]
	test r13, r13
	jz .registry_bad
	test r14, r14
	jz .registry_bad
	test r11, r11
	jz .registry_bad
	mov eax, 8
	mov rdi, r11
	mov rsi, r10
	mov edx, 1
	int 0x80
	test rax, rax
	jnz .registry_bad
	and rsp, -16
	sub rsp, 384
	mov rbp, rsp
	cmp r12d, 2
	je .registry_client
	cmp r12d, 4
	je .registry_client
	cmp r12d, 1
	je .registry_provider
	cmp r12d, 3
	jne .registry_bad

.registry_provider:
	call .registry_request
	call .registry_reply
	cmp dword [rbp + 120], 0
	jne .registry_bad
	cmp [rbp + 128], rbx
	jne .registry_bad
	mov r11, [rbp + 144]
	cmp r12d, 1
	jne .registry_provider_restart_mark
	jmp .registry_provider_wait
.registry_provider_restart_mark:
.registry_provider_wait:
	call .registry_receive_init
	mov eax, CHILD_SYSCALL_RECEIVE
	mov rdi, r11
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz .registry_bad
	cmp dword [rbp + 88], 0x676e6970
	jne .registry_bad
	jmp .registry_wait_terminate

.registry_client:
	call .registry_request
	call .registry_reply
	cmp dword [rbp + 120], 0
	jne .registry_bad
	cmp [rbp + 136], rbx
	jne .registry_bad
	mov r11, [rbp + 128]
	call .registry_ping
	test rax, rax
	jnz .registry_bad
	cmp r12d, 4
	je .registry_exit_ok
.registry_wait_closed:
	call .registry_ping
	test rax, rax
	jz .registry_yield_closed
	cmp rax, -11
	je .registry_yield_closed
	cmp rax, -32
	je .registry_closed
	cmp rax, -128
	je .registry_closed
	cmp rax, -9
	jne .registry_bad
.registry_closed:
.registry_exit_ok:
	xor edi, edi
	jmp .registry_exit
.registry_yield_closed:
	mov eax, CHILD_SYSCALL_YIELD
	int 0x80
	jmp .registry_wait_closed

.registry_wait_terminate:
	mov eax, CHILD_SYSCALL_YIELD
	int 0x80
	jmp .registry_wait_terminate

.registry_request:
	mov dword [rbp + 0], 112
	mov word [rbp + 4], 1
	mov word [rbp + 6], 0
	mov qword [rbp + 8], 0
	mov qword [rbp + 16], 0
	mov qword [rbp + 24], 0
	mov qword [rbp + 32], 0
	mov qword [rbp + 40], 0
	mov dword [rbp + 48], 0
	mov dword [rbp + 52], 0
	mov dword [rbp + 56], 32
	mov word [rbp + 60], 0
	mov word [rbp + 62], 0
	mov dword [rbp + 64], 0
	mov dword [rbp + 68], 80
	mov qword [rbp + 72], 0
	mov dword [rbp + 80], REGISTRY_MAGIC
	mov word [rbp + 84], 1
	mov ax, 5
	cmp r12d, 1
	je .registry_request_publish
	cmp r12d, 3
	jne .registry_request_opcode_ready
.registry_request_publish:
	mov ax, 1
.registry_request_opcode_ready:
	mov [rbp + 86], ax
	mov dword [rbp + 88], 32
	mov dword [rbp + 92], 0
	mov rax, rbx
	shl rax, 8
	or rax, r12
	mov [rbp + 96], rax
	mov [rbp + 104], r15
.registry_request_send:
	mov eax, CHILD_SYSCALL_SEND
	mov rdi, r13
	mov rsi, rbp
	int 0x80
	cmp rax, -9
	je .registry_request_retry
	cmp rax, -11
	je .registry_request_retry
	test rax, rax
	jnz .registry_bad
	ret
.registry_request_retry:
	mov eax, CHILD_SYSCALL_YIELD
	int 0x80
	jmp .registry_request_send

.registry_reply:
	call .registry_receive_init
	mov eax, CHILD_SYSCALL_RECEIVE
	mov rdi, r14
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz .registry_bad
	cmp dword [rbp + 88], REGISTRY_MAGIC
	jne .registry_bad
	ret

.registry_receive_init:
	mov dword [rbp + 0], 344
	mov word [rbp + 4], 1
	mov word [rbp + 6], CHILD_WAIT
	mov qword [rbp + 8], 0
	mov qword [rbp + 16], -1
	mov qword [rbp + 24], 0
	mov dword [rbp + 32], 256
	mov word [rbp + 36], 0
	mov word [rbp + 38], 0
	mov dword [rbp + 40], 0
	mov dword [rbp + 44], 88
	mov qword [rbp + 48], 0
	mov qword [rbp + 56], 0
	mov qword [rbp + 64], 0
	mov qword [rbp + 72], 0
	mov qword [rbp + 80], 0
	ret

.registry_ping:
	mov dword [rbp + 0], 84
	mov word [rbp + 4], 1
	mov word [rbp + 6], 0
	mov qword [rbp + 8], 0
	mov qword [rbp + 16], 0
	mov qword [rbp + 24], 0
	mov qword [rbp + 32], 0
	mov qword [rbp + 40], 0
	mov dword [rbp + 48], 0
	mov dword [rbp + 52], 0
	mov dword [rbp + 56], 4
	mov word [rbp + 60], 0
	mov word [rbp + 62], 0
	mov dword [rbp + 64], 0
	mov dword [rbp + 68], 80
	mov qword [rbp + 72], 0
	mov dword [rbp + 80], 0x676e6970
	mov eax, CHILD_SYSCALL_SEND
	mov rdi, r11
	mov rsi, rbp
	int 0x80
	ret

.registry_bad:
	mov edi, 91
.registry_exit:
	mov eax, CHILD_SYSCALL_EXIT
	int 0x80
	ud2
production_registry_child_end:

section .note.GNU-stack noalloc noexec nowrite progbits
