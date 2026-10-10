bits 64

%include "zero_syscall_numbers.inc"
%include "serial_tx_wire.inc"

section .text.production_member_registry_child
global production_registry_child_start
global production_registry_child_end

production_registry_child_start:
	%define CHILD_WAIT 1
	%define CHILD_MAGIC 0x5a524342
	%define CHILD_REGISTRY_MAGIC 0x5a524547
	%define SERIAL_TRANSACTION_TAG_BASE 0x53455249414c0000
	%define SERIAL_PROBE_TRANSACTION_TAG 0x53455249414c00ff
	%define SERIAL_ACCEPTANCE_PAYLOAD_SIZE 13
	%define SERIAL_ACCEPTANCE_FRAME_SIZE 29
	%define SERIAL_SECOND_PAYLOAD_SIZE 8
	%define SERIAL_SECOND_FRAME_SIZE 24
	%define SERIAL_PAYLOAD_PREFIX 0x2d32752d74726175
	%define SERIAL_PAYLOAD_SUFFIX 0x73736170
	%define SERIAL_SECOND_PAYLOAD 0x0a34752d74726175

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
	mov eax, SYSCALL_MEMORY_MAP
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
	cmp r12d, 5
	je .registry_client
	cmp r12d, 6
	je .registry_client
	cmp r12d, 7
	je .registry_client
	cmp r12d, 8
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
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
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
	cmp r12d, 5
	je .registry_serial_client
	cmp r12d, 6
	je .registry_serial_client
	cmp r12d, 7
	je .registry_serial_client
	cmp r12d, 8
	je .registry_serial_client
	call .registry_ping
	test rax, rax
	jnz .registry_bad
	cmp r12d, 4
	je .registry_exit_ok
	call .registry_client_ready
.registry_wait_closed:
	call .registry_ping
	test rax, rax
	jz .registry_yield_closed
	cmp rax, -SYSCALL_EAGAIN
	je .registry_yield_closed
	cmp rax, -SYSCALL_EOBJCLOSED
	je .registry_closed
	cmp rax, -SYSCALL_EPEERDEAD
	je .registry_closed
	cmp rax, -SYSCALL_EKEYREVOKED
	je .registry_closed
	cmp rax, -SYSCALL_EBADF
	jne .registry_bad
.registry_closed:
.registry_exit_ok:
	xor edi, edi
	jmp .registry_exit
.registry_yield_closed:
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .registry_wait_closed
.registry_serial_client:
	call .registry_serial_tx
	test rax, rax
	jnz .registry_bad
	cmp r12d, 6
	jne .registry_exit_ok
.registry_serial_wait_closed:
	call .registry_serial_probe
	test rax, rax
	jz .registry_serial_yield_closed
	cmp rax, -SYSCALL_EAGAIN
	je .registry_serial_yield_closed
	cmp rax, -SYSCALL_EOBJCLOSED
	je .registry_exit_ok
	cmp rax, -SYSCALL_EPEERDEAD
	je .registry_exit_ok
	cmp rax, -SYSCALL_EKEYREVOKED
	je .registry_exit_ok
	cmp rax, -SYSCALL_EBADF
	je .registry_exit_ok
	jmp .registry_bad
.registry_serial_yield_closed:
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .registry_serial_wait_closed

.registry_serial_probe:
	mov dword [rbp + 0], 96
	mov word [rbp + 4], 1
	mov word [rbp + 6], 0
	mov qword [rbp + 8], 0
	mov qword [rbp + 16], 0
	mov qword [rbp + 24], 0
	mov rax, SERIAL_PROBE_TRANSACTION_TAG
	mov [rbp + 32], rax
	mov qword [rbp + 40], 0
	mov dword [rbp + 48], SERIAL_TX_OPCODE
	mov dword [rbp + 52], 0
	mov dword [rbp + 56], SERIAL_TX_HEADER_SIZE
	mov word [rbp + 60], 0
	mov word [rbp + 62], 0
	mov dword [rbp + 64], 0
	mov dword [rbp + 68], 80
	mov qword [rbp + 72], 0
	mov dword [rbp + 80 + SERIAL_TX_MAGIC_OFFSET], SERIAL_TX_MAGIC
	mov word [rbp + 80 + SERIAL_TX_VERSION_OFFSET], SERIAL_TX_VERSION
	mov word [rbp + 80 + SERIAL_TX_FLAGS_OFFSET], 0
	mov dword [rbp + 80 + SERIAL_TX_PAYLOAD_LENGTH_OFFSET], 0
	mov dword [rbp + 80 + SERIAL_TX_RESERVED_OFFSET], 0
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, r11
	mov rsi, rbp
	int 0x80
	ret

.registry_wait_terminate:
	mov eax, SYSCALL_THREAD_YIELD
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
	mov dword [rbp + 80], CHILD_REGISTRY_MAGIC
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
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, r13
	mov rsi, rbp
	int 0x80
	cmp rax, -SYSCALL_EBADF
	je .registry_request_retry
	cmp rax, -SYSCALL_EAGAIN
	je .registry_request_retry
	test rax, rax
	jnz .registry_bad
	ret
.registry_request_retry:
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .registry_request_send

.registry_reply:
	call .registry_receive_init
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, r14
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz .registry_bad
	cmp dword [rbp + 88], CHILD_REGISTRY_MAGIC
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
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, r11
	mov rsi, rbp
	int 0x80
	ret

.registry_serial_tx:
	mov dword [rbp + 0], 109
	mov word [rbp + 4], 1
	mov word [rbp + 6], 0
	mov qword [rbp + 8], 0
	mov qword [rbp + 16], 0
	mov qword [rbp + 24], 0
	mov rax, SERIAL_TRANSACTION_TAG_BASE
	or rax, r12
	mov [rbp + 32], rax
	mov qword [rbp + 40], 0
	mov dword [rbp + 48], SERIAL_TX_OPCODE
	mov dword [rbp + 52], 0
	mov dword [rbp + 56], SERIAL_ACCEPTANCE_FRAME_SIZE
	mov word [rbp + 60], 0
	mov word [rbp + 62], 0
	mov dword [rbp + 64], 0
	mov dword [rbp + 68], 80
	mov qword [rbp + 72], 0
	mov dword [rbp + 80 + SERIAL_TX_MAGIC_OFFSET], SERIAL_TX_MAGIC
	cmp r12d, 8
	jne .registry_serial_magic_ready
	inc dword [rbp + 80 + SERIAL_TX_MAGIC_OFFSET]
.registry_serial_magic_ready:
	mov word [rbp + 80 + SERIAL_TX_VERSION_OFFSET], SERIAL_TX_VERSION
	mov word [rbp + 80 + SERIAL_TX_FLAGS_OFFSET], 0
	mov dword [rbp + 80 + SERIAL_TX_PAYLOAD_LENGTH_OFFSET], SERIAL_ACCEPTANCE_PAYLOAD_SIZE
	mov dword [rbp + 80 + SERIAL_TX_RESERVED_OFFSET], 0
	mov rax, SERIAL_PAYLOAD_PREFIX
	mov [rbp + 96], rax
	mov dword [rbp + 104], SERIAL_PAYLOAD_SUFFIX
	cmp r12d, 5
	jne .registry_serial_payload_ready
	mov byte [rbp + 102], '3'
.registry_serial_payload_ready:
	cmp r12d, 7
	jne .registry_serial_payload_final
	mov dword [rbp + 56], SERIAL_SECOND_FRAME_SIZE
	mov dword [rbp + 88], SERIAL_SECOND_PAYLOAD_SIZE
	mov rax, SERIAL_SECOND_PAYLOAD
	mov [rbp + 96], rax
	%if ZERO_PRODUCTION_SMOKE_INJECT_MASK & 4
	  mov byte [rbp + 101], 'x'
	%endif
.registry_serial_payload_final:
	cmp r12d, 7
	je .registry_serial_send
	mov byte [rbp + 108], 10
.registry_serial_send:
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, r11
	mov rsi, rbp
	int 0x80
	ret

.registry_client_ready:
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, r13
	mov rsi, rbp
	int 0x80
	cmp rax, -SYSCALL_EAGAIN
	je .registry_client_ready
	test rax, rax
	jnz .registry_bad
	ret

.registry_bad:
	mov edi, 91
.registry_exit:
	mov eax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
production_registry_child_end:

section .note.GNU-stack noalloc noexec nowrite progbits