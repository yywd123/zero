bits 64

%include "zero_syscall_numbers.inc"

%define BROKER_CHILD_ROLE_PROVIDER 0x101
%define BROKER_CHILD_ROLE_CLIENT 0x102
%define BROKER_CHILD_ROLE_ROLLBACK 0x103

section .text.production_init_start
global _start
global registry_broker_child_start
global registry_broker_child_end
extern registry_broker_main

_start:
	call registry_broker_main
	ud2

registry_broker_child_start:
	mov r12, rdi
	mov eax, SYSCALL_MEMORY_MAP
	mov rdi, 0x100000001
	mov rsi, 0x600000
	mov rdx, 3
	int 0x80
	test rax, rax
	jnz .bad
	mov rdi, [r12]
	cmp rdi, BROKER_CHILD_ROLE_PROVIDER
	je .provider
	cmp rdi, BROKER_CHILD_ROLE_CLIENT
	je .client
	cmp rdi, BROKER_CHILD_ROLE_ROLLBACK
	je .rollback
	mov edi, 90
	jmp .exit

.provider:

.wait_provider_endpoint:
	mov rsi, [0x600000 + 40]
	test rsi, rsi
	jnz .provider_receive
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_provider_endpoint
.provider_receive:
	and rsp, -16
	sub rsp, 128
	mov dword [rsp + 0], 96
	mov word [rsp + 4], 1
	mov word [rsp + 6], 1
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0
	mov dword [rsp + 32], 8
	mov word [rsp + 36], 0
	mov word [rsp + 38], 0
	mov dword [rsp + 40], 0
	mov dword [rsp + 44], 88
	mov qword [rsp + 48], 0
	mov qword [rsp + 56], 0
	mov qword [rsp + 64], 0
	mov qword [rsp + 72], 0
	mov qword [rsp + 80], 0
	mov eax, 0x7f000502
	mov rdi, rsi
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz .bad
	cmp dword [rsp + 72], 4
	jne .bad
	cmp dword [rsp + 88], 0x676e6970
	jne .bad
	jmp .wait_watch

.client:
	and rsp, -16
	sub rsp, 320
	mov dword [rsp + 0], 88
	mov word [rsp + 4], 1
	mov word [rsp + 6], 1
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0
	mov qword [rsp + 32], 1
	mov qword [rsp + 40], 2
	mov dword [rsp + 48], 3
	mov dword [rsp + 52], 0
	mov dword [rsp + 56], 4
	mov word [rsp + 60], 0
	mov word [rsp + 62], 0
	mov dword [rsp + 64], 0
	mov dword [rsp + 68], 80
	mov qword [rsp + 72], 0
	mov dword [rsp + 80], 0x676e6970
.wait_connect:
	mov rsi, [0x600000 + 32]
	test rsi, rsi
	jnz .send
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_connect
.send:
	mov eax, 0x7f000501
	mov rdi, rsi
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz .bad
	xor edi, edi
	jmp .exit
.wait_watch:
.receive_added:
	call .init_watch_receive
	mov eax, 0x7f000502
	mov rdi, [0x600000 + 184]
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz .bad
	mov qword [0x600000 + 192], 1
	cmp word [rsp + 120], 1
	jne .bad
.wait_overflow:
	cmp qword [0x600000 + 200], 1
	je .receive_overflow
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_overflow
.receive_overflow:
	call .init_watch_receive
	mov eax, 0x7f000502
	mov rdi, [0x600000 + 184]
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz .bad
	cmp word [rsp + 120], 3
	je .got_overflow
	mov qword [0x600000 + 280], 1
.wait_overflow_retry:
	cmp qword [0x600000 + 288], 1
	je .receive_overflow
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_overflow_retry
.got_overflow:
	mov qword [0x600000 + 208], 1
.wait_rescan1:
	cmp qword [0x600000 + 232], 1
	je .map_rescan1
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_rescan1
.map_rescan1:
	mov eax, SYSCALL_MEMORY_MAP
	mov rdi, [0x600000 + 216]
	mov rsi, 0x720000
	mov rdx, 3
	int 0x80
	test rax, rax
	jns .bad
	mov eax, SYSCALL_MEMORY_MAP
	mov rsi, 0x720000
	mov rdx, 1
	int 0x80
	test rax, rax
	jnz .bad
	cmp qword [0x600000 + 224], 8
	jne .bad
	xor ecx, ecx
.check_property_offsets:
	mov eax, ecx
	imul eax, 192
	mov edx, ecx
	imul edx, 512
	add edx, 1536
	cmp dword [0x720000 + rax + 144], 8
	jne .bad
	cmp dword [0x720000 + rax + 148], edx
	jne .bad
	inc ecx
	cmp ecx, 8
	jne .check_property_offsets
	cmp byte [0x720000], 7
	jne .bad
	cmp qword [0x720000 + 120], 1
	jb .bad
	cmp byte [0x720000 + 5631], 0
	jne .bad
	mov qword [0x600000 + 240], 1
.wait_rescan2:
	cmp qword [0x600000 + 264], 1
	je .map_rescan2
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .wait_rescan2
.map_rescan2:
	mov eax, SYSCALL_MEMORY_MAP
	mov rdi, [0x600000 + 248]
	mov rsi, 0x740000
	mov rdx, 1
	int 0x80
	test rax, rax
	jnz .bad
	cmp qword [0x600000 + 256], 6
	jne .bad
	cmp byte [0x740000], 7
	jne .bad
	mov qword [0x600000 + 272], 1
	xor edi, edi
	jmp .exit
.init_watch_receive:
	pop r11
	mov dword [rsp + 0], 264
	mov word [rsp + 4], 1
	mov word [rsp + 6], 1
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], -1
	mov qword [rsp + 24], 0
	mov dword [rsp + 32], 176
	mov word [rsp + 36], 0
	mov word [rsp + 38], 0
	mov dword [rsp + 40], 0
	mov dword [rsp + 44], 88
	mov qword [rsp + 48], 0
	mov qword [rsp + 56], 0
	mov qword [rsp + 64], 0
	mov qword [rsp + 72], 0
	mov qword [rsp + 80], 0
	push r11
	ret

.rollback:
	mov qword [0x600000 + 120], 1
	xor edi, edi
	jmp .exit
.bad:
	mov edi, 91
.exit:
	mov eax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
registry_broker_child_end:

section .note.GNU-stack noalloc noexec nowrite progbits
