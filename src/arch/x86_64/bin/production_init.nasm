bits 64

%include "zero_syscall_numbers.inc"

section .text.production_init_start
global _start
global production_debug_child_start
global production_debug_child_end
global production_registry_child_start
global production_registry_child_end
%if ZERO_PRODUCTION_DEVICE_ACCEPTANCE
  global production_experimental_com2_child_start
  global production_experimental_com2_child_end
  global production_experimental_vga_child_start
  global production_experimental_vga_child_end
%endif
extern init_main

_start:
	call init_main
	ud2

production_debug_child_start:
	mov eax, SYSCALL_DEBUG_WRITE
	lea rdi, [rel .marker]
	mov esi, .marker_end - .marker
	int 0x80
	cmp rax, -SYSCALL_EPERM
	jne .failed
	xor edi, edi
	jmp .exit
.failed:
	mov edi, 1
.exit:
	mov eax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
.marker:
	db 'zero: unauthorized child debug marker', 10
.marker_end:
production_debug_child_end:

production_registry_child_start:
	%define CHILD_WAIT 1
	%define CHILD_MAGIC 0x5a524342
	%define CHILD_REGISTRY_MAGIC 0x5a524547
	%define SERIAL_TRANSACTION_TAG_BASE 0x53455249414c0000
	%define SERIAL_PROBE_TRANSACTION_TAG 0x53455249414c00ff
	%define SERIAL_TX_MAGIC 0x5854535a
	%define SERIAL_TX_VERSION 1
	%define SERIAL_TX_OPCODE 1
	%define SERIAL_TX_HEADER_SIZE 16
	%define SERIAL_TX_MAGIC_OFFSET 0
	%define SERIAL_TX_VERSION_OFFSET 4
	%define SERIAL_TX_FLAGS_OFFSET 6
	%define SERIAL_TX_PAYLOAD_LENGTH_OFFSET 8
	%define SERIAL_TX_RESERVED_OFFSET 12
	%define SERIAL_TX_PAYLOAD_OFFSET 16
	%define SERIAL_TX_MAX_PAYLOAD 16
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

%if ZERO_PRODUCTION_DEVICE_ACCEPTANCE
production_experimental_com2_child_start:
	%define DEVICE_PIO_READ 0x7f000111
	%define DEVICE_PIO_WRITE 0x7f000112
	%define DEVICE_IRQ_ARM 0x7f000113
	%define DEVICE_IRQ_WAIT 0x7f000114
	%define DEVICE_IRQ_DELIVERY_READ 0x7f000115
	%define DEVICE_IRQ_ACK 0x7f000116
	%define DEVICE_IRQ_MASK 0x7f000117
	%define DEVICE_BOOTSTRAP_MAGIC 0x5a444556
	%define DEVICE_STATUS_MAGIC 0x5a445253
	%define DEVICE_BOOTSTRAP_COM2 1
	%define DEVICE_DRIVER_READY 1
	%define DEVICE_STATUS_ADDRESS 0x0000000000920000
	%define DEVICE_REGISTRY_MAGIC 0x5a524547
	%define DEVICE_DRIVER_READY_ACCEPTED 1
	%define DEVICE_REGISTRY_TRANSACTION_TAG 0x53455249414c0001
	%define DEVICE_UART_TX_WAIT_NS 1000000000

	cmp dword [rdi], DEVICE_BOOTSTRAP_MAGIC
	jne .com2_bad_bootstrap
	cmp word [rdi + 4], 1
	jne .com2_bad_bootstrap
	cmp word [rdi + 6], DEVICE_BOOTSTRAP_COM2
	jne .com2_bad_bootstrap
	cmp dword [rdi + 8], 128
	jne .com2_bad_bootstrap
	cmp rsi, 128
	jne .com2_bad_bootstrap
	cmp dword [rdi + 12], 0
	jne .com2_bad_bootstrap
	mov r12, [rdi + 16]
	mov r13, [rdi + 24]
	mov r14, [rdi + 32]
	mov r15, [rdi + 48]
	test r12, r12
	jz .com2_bad_bootstrap
	test r13, r13
	jz .com2_bad_bootstrap
	test r14, r14
	jz .com2_bad_bootstrap
	test r15, r15
	jz .com2_bad_bootstrap
	cmp qword [rdi + 40], 0
	jne .com2_bad_bootstrap
	cmp qword [rdi + 96], 0
	je .com2_bad_bootstrap
	cmp qword [rdi + 104], 0
	je .com2_bad_bootstrap
	cmp qword [rdi + 112], 0
	je .com2_bad_bootstrap
	cmp qword [rdi + 120], 0
	je .com2_bad_bootstrap

	and rsp, -16
	sub rsp, 512
	mov rbp, rsp
	mov rax, [rdi + 96]
	mov [rbp + 456], rax
	mov rax, [rdi + 104]
	mov [rbp + 464], rax
	mov rax, [rdi + 112]
	mov [rbp + 480], rax
	mov rax, [rdi + 120]
	mov [rbp + 496], rax
	mov rax, [rdi + 56]
	mov [rsp + 128], rax
	mov rax, [rdi + 64]
	mov [rsp + 136], rax
	mov rax, [rdi + 72]
	mov [rsp + 144], rax
	mov rax, [rdi + 80]
	mov [rsp + 152], rax
	xor ebx, ebx

	; Keep interrupts disabled while establishing a neutral 8N1 FIFO state.
	mov esi, 3
	mov ecx, 3
	call .com2_write
	test rax, rax
	jnz .com2_fail_setup
	mov esi, 1
	xor ecx, ecx
	call .com2_write
	test rax, rax
	jnz .com2_fail_setup
	mov esi, 4
	mov ecx, 8
	call .com2_write
	test rax, rax
	jnz .com2_fail_setup
	mov esi, 2
	mov ecx, 7
	call .com2_write
	test rax, rax
	jnz .com2_fail_setup
	mov esi, 2
	call .com2_read
	test rax, rax
	js .com2_fail_setup

	mov eax, DEVICE_IRQ_ARM
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz .com2_fail_arm
	mov bl, 1

	; THR is empty after neutralization, so enabling THRE provokes IRQ3.
	mov esi, 1
	mov ecx, 2
	call .com2_write
	test rax, rax
	jnz .com2_fail_enable

	mov dword [rsp + 0], 48
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov [rsp + 8], r15
	mov qword [rsp + 16], 0
	mov qword [rsp + 24], 0
	mov qword [rsp + 32], 0
	mov qword [rsp + 40], 0
	mov eax, DEVICE_IRQ_WAIT
	mov rdi, r14
	mov rsi, rsp
	int 0x80
	test rax, rax
	jnz .com2_fail_wait

	mov eax, DEVICE_IRQ_DELIVERY_READ
	mov rdi, r14
	lea rsi, [rsp + 48]
	mov edx, 64
	xor r10d, r10d
	int 0x80
	cmp rax, 64
	jne .com2_fail_delivery
	cmp word [rsp + 48], 7
	jne .com2_fail_delivery
	cmp dword [rsp + 52], 64
	jne .com2_fail_delivery
	mov r8, [rsp + 56]
	mov r9, [rsp + 64]
	mov rax, r8
	or rax, r9
	jz .com2_fail_delivery

	; Disable the UART source before acknowledging the mediated delivery.
	mov esi, 1
	xor ecx, ecx
	call .com2_write
	test rax, rax
	jnz .com2_fail_disable
	mov eax, DEVICE_IRQ_ACK
	mov rdi, r14
	mov rsi, r8
	mov rdx, r9
	mov r10d, 2
	int 0x80
	test rax, rax
	jnz .com2_fail_ack
	mov eax, DEVICE_IRQ_MASK
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz .com2_fail_mask
	xor ebx, ebx
	call .com2_neutralize
	test rax, rax
	jnz .com2_fail_neutralize
	mov dword [DEVICE_STATUS_ADDRESS + 0], DEVICE_STATUS_MAGIC
	mov word [DEVICE_STATUS_ADDRESS + 4], 1
	mov word [DEVICE_STATUS_ADDRESS + 6], DEVICE_BOOTSTRAP_COM2
	mov dword [DEVICE_STATUS_ADDRESS + 8], 64
	mov rax, [rsp + 128]
	mov [DEVICE_STATUS_ADDRESS + 16], rax
	mov rax, [rsp + 136]
	mov [DEVICE_STATUS_ADDRESS + 24], rax
	mov rax, [rsp + 144]
	mov [DEVICE_STATUS_ADDRESS + 32], rax
	mov rax, [rsp + 152]
	mov [DEVICE_STATUS_ADDRESS + 40], rax
	mov qword [DEVICE_STATUS_ADDRESS + 48], 0
	mov qword [DEVICE_STATUS_ADDRESS + 56], 0
	mov dword [DEVICE_STATUS_ADDRESS + 12], DEVICE_DRIVER_READY
.com2_wait_ready_accepted:
	cmp qword [DEVICE_STATUS_ADDRESS + 56], DEVICE_DRIVER_READY_ACCEPTED
	je .com2_ready_accepted
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .com2_wait_ready_accepted
.com2_ready_accepted:
	call .com2_registry_publish
	test rax, rax
	jnz .com2_fail_registry
.com2_receive_next:
	call .com2_receive_init
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, [rbp + 168]
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz .com2_fail_receive
	cmp dword [rsp + 64], SERIAL_TX_OPCODE
	jne .com2_drop_request
	cmp dword [rsp + 88 + SERIAL_TX_MAGIC_OFFSET], SERIAL_TX_MAGIC
	jne .com2_drop_request
	cmp word [rsp + 88 + SERIAL_TX_VERSION_OFFSET], SERIAL_TX_VERSION
	jne .com2_drop_request
	cmp word [rsp + 88 + SERIAL_TX_FLAGS_OFFSET], 0
	jne .com2_drop_request
	mov r9d, [rsp + 88 + SERIAL_TX_PAYLOAD_LENGTH_OFFSET]
	cmp r9d, SERIAL_TX_MAX_PAYLOAD
	ja .com2_drop_request
	cmp dword [rsp + 88 + SERIAL_TX_RESERVED_OFFSET], 0
	jne .com2_drop_request
	mov eax, r9d
	add eax, SERIAL_TX_HEADER_SIZE
	cmp dword [rsp + 72], eax
	jne .com2_drop_request
	lea r8, [rsp + 88 + SERIAL_TX_PAYLOAD_OFFSET]
	test r9d, r9d
	jz .com2_tx_complete
.com2_tx_next:
	mov eax, SYSCALL_CLOCK_MONOTONIC
	int 0x80
	test rax, rax
	js .com2_fail_transmit
	add rax, DEVICE_UART_TX_WAIT_NS
	jc .com2_fail_transmit
	mov [rsp + 120], rax
.com2_tx_wait_thre:
	mov esi, 5
	call .com2_read
	test rax, rax
	js .com2_fail_transmit
	test al, 0x20
	jnz .com2_tx_write
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	mov eax, SYSCALL_CLOCK_MONOTONIC
	int 0x80
	test rax, rax
	js .com2_fail_transmit
	cmp rax, [rsp + 120]
	jb .com2_tx_wait_thre
	jmp .com2_fail_transmit
.com2_tx_write:
	xor esi, esi
	movzx ecx, byte [r8]
	call .com2_write
	test rax, rax
	jnz .com2_fail_transmit
	inc r8
	dec r9d
	jnz .com2_tx_next
	mov eax, SYSCALL_CLOCK_MONOTONIC
	int 0x80
	test rax, rax
	js .com2_fail_transmit
	add rax, DEVICE_UART_TX_WAIT_NS
	jc .com2_fail_transmit
	mov [rsp + 120], rax
.com2_tx_wait_temt:
	mov esi, 5
	call .com2_read
	test rax, rax
	js .com2_fail_transmit
	test al, 0x40
	jnz .com2_tx_complete
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	mov eax, SYSCALL_CLOCK_MONOTONIC
	int 0x80
	test rax, rax
	js .com2_fail_transmit
	cmp rax, [rsp + 120]
	jb .com2_tx_wait_temt
	jmp .com2_fail_transmit
.com2_tx_complete:
	inc qword [DEVICE_STATUS_ADDRESS + 56]
	jmp .com2_receive_next
.com2_drop_request:
	jmp .com2_receive_next

.com2_bad_bootstrap:
	mov ebx, 1
	jmp .com2_exit
.com2_fail_setup:
	mov ebx, 2
	jmp .com2_cleanup
.com2_fail_arm:
	mov ebx, 3
	jmp .com2_cleanup
.com2_fail_enable:
	mov ebx, 4
	jmp .com2_cleanup
.com2_fail_wait:
	mov ebx, 5
	jmp .com2_cleanup
.com2_fail_delivery:
	mov ebx, 6
	jmp .com2_cleanup
.com2_fail_disable:
	mov ebx, 7
	jmp .com2_cleanup
.com2_fail_ack:
	mov ebx, 8
	jmp .com2_cleanup
.com2_fail_mask:
	mov ebx, 9
	jmp .com2_cleanup
.com2_fail_neutralize:
	mov ebx, 10
	jmp .com2_close
.com2_fail_registry:
	neg eax
	mov ebx, eax
	jmp .com2_cleanup
.com2_fail_receive:
	mov ebx, 12
	jmp .com2_cleanup
.com2_fail_request_opcode:
	mov ebx, 13
	jmp .com2_cleanup
.com2_fail_request_magic:
	mov ebx, 15
	jmp .com2_cleanup
.com2_fail_request_version:
	mov ebx, 16
	jmp .com2_cleanup
.com2_fail_request_flags:
	mov ebx, 17
	jmp .com2_cleanup
.com2_fail_request_payload_length:
	mov ebx, 18
	jmp .com2_cleanup
.com2_fail_request_reserved:
	mov ebx, 19
	jmp .com2_cleanup
.com2_fail_request_inline_length:
	mov ebx, 20
	jmp .com2_cleanup
.com2_fail_transmit:
	mov ebx, 14
	jmp .com2_cleanup
.com2_cleanup:
	mov esi, 1
	xor ecx, ecx
	call .com2_write
	test bl, bl
	jz .com2_neutralize_cleanup
	mov eax, DEVICE_IRQ_MASK
	mov rdi, r14
	int 0x80
.com2_neutralize_cleanup:
	call .com2_neutralize
.com2_close:
	test ebx, ebx
	jz .com2_close_handles
	mov eax, ebx
	add rax, 0x100
	mov [DEVICE_STATUS_ADDRESS + 48], rax
	mov dword [DEVICE_STATUS_ADDRESS + 12], 0x100
.com2_close_handles:
	mov eax, SYSCALL_CAP_CLOSE
	mov rdi, r14
	int 0x80
	mov eax, SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	mov eax, SYSCALL_CAP_CLOSE
	mov rdi, r12
	int 0x80
.com2_exit:
	mov edi, ebx
	mov eax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2

.com2_write:
	mov eax, DEVICE_PIO_WRITE
	mov rdi, r13
	mov edx, 1
	mov r10d, ecx
	int 0x80
	ret
.com2_read:
	mov eax, DEVICE_PIO_READ
	mov rdi, r13
	mov edx, 1
	int 0x80
	ret
.com2_registry_publish:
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
	mov dword [rbp + 80], DEVICE_REGISTRY_MAGIC
	mov word [rbp + 84], 1
	mov word [rbp + 86], 1
	mov dword [rbp + 88], 32
	mov dword [rbp + 92], 0
	mov rax, DEVICE_REGISTRY_TRANSACTION_TAG
	mov [rbp + 96], rax
	mov rax, [rbp + 480]
	mov [rbp + 104], rax
.com2_registry_send_retry:
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, [rbp + 456]
	mov rsi, rbp
	int 0x80
	cmp rax, -SYSCALL_EAGAIN
	jne .com2_registry_sent
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .com2_registry_send_retry
.com2_registry_sent:
	test rax, rax
	jnz .com2_registry_send_failed
	call .com2_receive_init
	mov eax, ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, [rbp + 464]
	mov rsi, rbp
	int 0x80
	test rax, rax
	jnz .com2_registry_receive_failed
	cmp dword [rbp + 88], DEVICE_REGISTRY_MAGIC
	jne .com2_registry_bad
	cmp dword [rbp + 120], 0
	jne .com2_registry_bad
	mov rax, [rbp + 496]
	cmp [rbp + 128], rax
	jne .com2_registry_bad
	mov rax, [rbp + 144]
	mov [rbp + 168], rax
	xor eax, eax
.com2_registry_done:
	ret
.com2_registry_send_failed:
	mov rax, -1
	ret
.com2_registry_receive_failed:
	mov rax, -2
	ret
.com2_registry_bad:
	mov rax, -3
	ret
.com2_receive_init:
	mov dword [rbp + 0], 344
	mov word [rbp + 4], 1
	mov word [rbp + 6], 1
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
.com2_neutralize:
	mov esi, 3
	mov ecx, 3
	call .com2_write
	mov [rsp + 112], rax
	mov esi, 1
	xor ecx, ecx
	call .com2_write
	cmp qword [rsp + 112], 0
	jne .com2_neutralize_mcr
	mov [rsp + 112], rax
.com2_neutralize_mcr:
	mov esi, 4
	xor ecx, ecx
	call .com2_write
	cmp qword [rsp + 112], 0
	jne .com2_neutralize_fifo
	mov [rsp + 112], rax
.com2_neutralize_fifo:
	mov esi, 2
	mov ecx, 7
	call .com2_write
	cmp qword [rsp + 112], 0
	jne .com2_neutralize_iir
	mov [rsp + 112], rax
.com2_neutralize_iir:
	mov esi, 2
	call .com2_read
	cmp qword [rsp + 112], 0
	jne .com2_neutralize_lsr
	test rax, rax
	jns .com2_neutralize_lsr
	mov [rsp + 112], rax
.com2_neutralize_lsr:
	mov esi, 5
	call .com2_read
	cmp qword [rsp + 112], 0
	jne .com2_neutralize_data
	test rax, rax
	jns .com2_neutralize_data
	mov [rsp + 112], rax
.com2_neutralize_data:
	xor esi, esi
	call .com2_read
	cmp qword [rsp + 112], 0
	jne .com2_neutralize_done
	test rax, rax
	jns .com2_neutralize_done
	mov [rsp + 112], rax
.com2_neutralize_done:
	mov rax, [rsp + 112]
	ret
production_experimental_com2_child_end:

production_experimental_vga_child_start:
	%define DEVICE_MMIO_MAP 0x7f00010b
	%define DEVICE_MMIO_UNMAP 0x7f00010c
	%define DEVICE_BOOTSTRAP_MAGIC 0x5a444556
	%define DEVICE_BOOTSTRAP_VGA 2
	%define VGA_MAP_ADDRESS 0x0000000000800000
	%define VGA_STATUS_ADDRESS 0x0000000000920000

	cmp dword [rdi], DEVICE_BOOTSTRAP_MAGIC
	jne .vga_bad_bootstrap
	cmp word [rdi + 4], 1
	jne .vga_bad_bootstrap
	cmp word [rdi + 6], DEVICE_BOOTSTRAP_VGA
	jne .vga_bad_bootstrap
	cmp dword [rdi + 8], 64
	jne .vga_bad_bootstrap
	cmp rsi, 64
	jne .vga_bad_bootstrap
	cmp dword [rdi + 12], 0
	jne .vga_bad_bootstrap
	mov r12, [rdi + 16]
	mov r13, [rdi + 40]
	test r12, r12
	jz .vga_bad_bootstrap
	test r13, r13
	jz .vga_bad_bootstrap
	cmp qword [rdi + 24], 0
	jne .vga_bad_bootstrap
	cmp qword [rdi + 32], 0
	jne .vga_bad_bootstrap
	cmp qword [rdi + 48], 0
	jne .vga_bad_bootstrap
	cmp qword [rdi + 56], 0
	jne .vga_bad_bootstrap

	and rsp, -16
	sub rsp, 64
	mov dword [rsp + 0], 64
	mov word [rsp + 4], 1
	mov word [rsp + 6], 0
	mov qword [rsp + 8], 0
	mov qword [rsp + 16], 4096
	mov qword [rsp + 24], VGA_MAP_ADDRESS
	mov qword [rsp + 32], 0x56474101
	mov rax, 0x5155454d555f3031
	mov [rsp + 40], rax
	mov dword [rsp + 48], 3
	mov dword [rsp + 52], 1
	mov qword [rsp + 56], 0
	mov eax, DEVICE_MMIO_MAP
	mov rdi, r13
	mov rsi, rsp
	int 0x80
	test rax, rax
	js .vga_fail_map
	mov r14, rax

	mov r15d, [VGA_MAP_ADDRESS + 4092]
	mov eax, r15d
	xor eax, 0x5aa5c33c
	mov [VGA_MAP_ADDRESS + 4092], eax
	mov edx, [VGA_MAP_ADDRESS + 4092]
	cmp edx, eax
	jne .vga_fail_access
	mov [VGA_MAP_ADDRESS + 4092], r15d
	mov eax, [VGA_MAP_ADDRESS + 4092]
	cmp eax, r15d
	jne .vga_fail_restore
	mov eax, DEVICE_MMIO_UNMAP
	mov rdi, r14
	int 0x80
	test rax, rax
	jnz .vga_fail_unmap
	mov qword [VGA_STATUS_ADDRESS], 1
.vga_wait_release:
	cmp qword [VGA_STATUS_ADDRESS + 8], 1
	je .vga_released
	mov eax, SYSCALL_THREAD_YIELD
	int 0x80
	jmp .vga_wait_release
.vga_released:
	xor ebx, ebx
	jmp .vga_close

.vga_bad_bootstrap:
	mov ebx, 1
	jmp .vga_exit
.vga_fail_map:
	mov ebx, 2
	jmp .vga_close
.vga_fail_access:
	mov ebx, 3
	jmp .vga_restore_unmap
.vga_fail_restore:
	mov ebx, 4
	jmp .vga_unmap
.vga_restore_unmap:
	mov [VGA_MAP_ADDRESS + 4092], r15d
.vga_unmap:
	mov eax, DEVICE_MMIO_UNMAP
	mov rdi, r14
	int 0x80
	jmp .vga_close
.vga_fail_unmap:
	mov ebx, 5
.vga_close:
	mov eax, SYSCALL_CAP_CLOSE
	mov rdi, r13
	int 0x80
	mov eax, SYSCALL_CAP_CLOSE
	mov rdi, r12
	int 0x80
.vga_exit:
	mov edi, ebx
	mov eax, SYSCALL_PROCESS_EXIT
	int 0x80
	ud2
production_experimental_vga_child_end:
%endif

section .note.GNU-stack noalloc noexec nowrite progbits
