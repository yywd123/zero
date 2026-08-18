bits 64
org 0x400000

%define LOCAL_SYSCALL_PROCESS_EXIT 3
%define LOCAL_SYSCALL_CAP_CLOSE 4
%define LOCAL_SYSCALL_MEMORY_CREATE 7
%define LOCAL_ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE 0x7f000400
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE 0x7f000500
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND 0x7f000501
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE 0x7f000502
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN 0x7f000503
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT 0x7f000504
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE 0x7f000300
%define LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL 0x7f000301

%define LOCAL_SYSCALL_EFAULT 14

%define LOCAL_CAP_RIGHT_TRANSFER (1 << 4)
%define LOCAL_CAP_RIGHT_CLOSE (1 << 5)
%define LOCAL_ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE (1 << 7)
%define LOCAL_CAP_RIGHT_WAIT_CANCEL (1 << 37)
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND (1 << 32)
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE (1 << 33)
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN (1 << 34)
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT (1 << 35)
%define CAP_ENTRY_TRANSFERABLE (1 << 0)
%define CAP_ENTRY_DELEGATABLE (1 << 1)
%define MEMORY_PROT_READ (1 << 0)
%define ENDPOINT_SHUTDOWN_SEND (1 << 0)
%define ENDPOINT_STATE_SEND_CLOSED (1 << 0)
%define LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_MOVE 2
%define KOBJECT_TYPE_MEMORY_SLICE 4

start:
	mov rbx, rdi
	lea rbp, [rsp - 512]
	mov dword [rbp], 56
	mov word [rbp + 4], 1
	mov word [rbp + 6], 0
	mov qword [rbp + 8], 0
	mov qword [rbp + 16], 0
	mov qword [rbp + 24], 0
	mov qword [rbp + 32], 0x1000
	mov dword [rbp + 40], MEMORY_PROT_READ
	mov dword [rbp + 44], CAP_ENTRY_TRANSFERABLE | CAP_ENTRY_DELEGATABLE
	mov qword [rbp + 48], LOCAL_CAP_RIGHT_TRANSFER | LOCAL_CAP_RIGHT_CLOSE
	mov dword [rbp + 64], 32
	mov word [rbp + 68], 1
	mov word [rbp + 70], 0
	mov qword [rbp + 72], 0
	mov rax, LOCAL_CAP_RIGHT_WAIT_CANCEL | LOCAL_CAP_RIGHT_CLOSE
	mov [rbp + 80], rax
	mov dword [rbp + 88], 0
	mov dword [rbp + 92], 0
	; endpoint inspect descriptor at +96
	mov dword [rbp + 96], 64
	mov word [rbp + 100], 1
	mov word [rbp + 102], 0
	mov qword [rbp + 104], 0
	; endpoint create descriptor at +416
	mov dword [rbp + 416], 80
	mov word [rbp + 420], 1
	mov word [rbp + 422], 0
	mov qword [rbp + 424], 0
	mov dword [rbp + 432], 1
	mov dword [rbp + 436], 8
	mov word [rbp + 440], 1
	mov word [rbp + 442], 0
	mov dword [rbp + 444], 8
	mov qword [rbp + 448], 0x1000
	mov qword [rbp + 456], 0x1000
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND | LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN
	mov rdx, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE | LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT
	or rdx, LOCAL_CAP_RIGHT_CLOSE
	or rax, rdx
	mov [rbp + 464], rax
	mov dword [rbp + 472], 0
	mov dword [rbp + 476], 0
	mov rax, 0x0000000100000001
	mov [rbp + 480], rax
	mov qword [rbp + 488], 0
	; endpoint send descriptor, attachment, and inline bytes at +160
	mov dword [rbp + 160], 116
	mov word [rbp + 164], 1
	mov word [rbp + 166], 0
	mov qword [rbp + 168], 0
	mov qword [rbp + 176], 0
	mov qword [rbp + 184], 0
	mov qword [rbp + 192], 0x1234
	mov qword [rbp + 200], 0x5678
	mov dword [rbp + 208], 9
	mov dword [rbp + 212], 0
	mov dword [rbp + 216], 4
	mov word [rbp + 220], 1
	mov word [rbp + 222], 0
	mov dword [rbp + 224], 80
	mov dword [rbp + 228], 112
	mov qword [rbp + 232], 0
	mov qword [rbp + 240], 0
	mov qword [rbp + 248], LOCAL_CAP_RIGHT_CLOSE
	mov dword [rbp + 256], 0
	mov word [rbp + 260], LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_ATTACHMENT_MOVE
	mov word [rbp + 262], KOBJECT_TYPE_MEMORY_SLICE
	mov qword [rbp + 264], 0
	mov dword [rbp + 272], 0x61746164
	; endpoint receive descriptor, attachment output, and inline output at +288
	mov dword [rbp + 288], 116
	mov word [rbp + 292], 1
	mov word [rbp + 294], 0
	mov qword [rbp + 296], 0
	mov qword [rbp + 304], 0
	mov qword [rbp + 312], 0
	mov dword [rbp + 320], 4
	mov word [rbp + 324], 1
	mov word [rbp + 326], 0
	mov dword [rbp + 328], 88
	mov dword [rbp + 332], 112
	mov qword [rbp + 336], 0
	mov qword [rbp + 344], 0
	mov qword [rbp + 352], 0
	mov qword [rbp + 360], 0
	mov qword [rbp + 368], 0
	mov qword [rbp + 376], 0
	mov qword [rbp + 384], 0
	mov qword [rbp + 392], 0
	mov dword [rbp + 400], 0
	test rbx, rbx
	jnz .descriptors_ready
	mov word [rbp + 440], 0
	mov qword [rbp + 448], 0
	mov qword [rbp + 456], 0
	mov word [rbp + 220], 0
	mov dword [rbp + 224], 0
	mov dword [rbp + 228], 80
	mov dword [rbp + 240], 0x61746164
	mov word [rbp + 324], 0
	mov dword [rbp + 328], 0
.descriptors_ready:

	mov rax, LOCAL_SYSCALL_MEMORY_CREATE
	mov rdi, 0x1000
	mov rsi, LOCAL_ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE | LOCAL_CAP_RIGHT_TRANSFER | LOCAL_CAP_RIGHT_CLOSE
	mov rdx, CAP_ENTRY_TRANSFERABLE | CAP_ENTRY_DELEGATABLE
	int 0x80
	test rax, rax
	js failed_1
	mov r12, rax
	mov [rbp + 16], rax

	mov rax, LOCAL_ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE
	mov rdi, rbp
	int 0x80
	test rax, rax
	js failed_2
	mov r13, rax
	test rbx, rbx
	jz .slice_ready
	mov [rbp + 240], rax
.slice_ready:

	mov rax, LOCAL_ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE
	lea rdi, [rbp + 1]
	int 0x80
	cmp rax, -22
	jne failed_3

	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE
	lea rdi, [rbp + 64]
	int 0x80
	test rax, rax
	js failed_4
	mov r14, rax

	mov rdi, rax
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL
	int 0x80
	test rax, rax
	jnz failed_5

	mov rdi, r14
	mov rax, LOCAL_ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL
	int 0x80
	cmp rax, -114
	jne failed_6

	mov rdi, r14
	call close_cap

	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE
	lea rdi, [rbp + 416]
	int 0x80
	test rax, rax
	js failed_7
	mov r15, rax

	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, r15
	lea rsi, [rbp + 160]
	int 0x80
	test rax, rax
	jnz failed_8

	mov word [rbp + 220], 0
	mov dword [rbp + 224], 0
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND
	mov rdi, r15
	lea rsi, [rbp + 160]
	int 0x80
	cmp rax, -11
	jne failed_9
	test rbx, rbx
	jz .queue_full_checked
	mov word [rbp + 220], 1
	mov dword [rbp + 224], 80
.queue_full_checked:

	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT
	mov rdi, r15
	lea rsi, [rbp + 96]
	int 0x80
	test rax, rax
	jnz failed_10
	cmp word [rbp + 112], 1
	jne failed_13
	cmp dword [rbp + 120], 1
	jne failed_14
	cmp dword [rbp + 124], 1
	jne failed_15
	cmp qword [rbp + 128], 4
	jne failed_16

	test rbx, rbx
	jz .receive_writable
	; A fitting copyout fault must leave the message and attachment queued.
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, r15
	mov rsi, receive_read_only
	int 0x80
	cmp rax, -LOCAL_SYSCALL_EFAULT
	jne failed_19

.receive_writable:
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE
	mov rdi, r15
	lea rsi, [rbp + 288]
	int 0x80
	test rax, rax
	jnz failed_17
	cmp qword [rbp + 336], 0x1234
	jne failed_18
	cmp qword [rbp + 344], 0x5678
	jne failed_18
	cmp dword [rbp + 352], 9
	jne failed_18
	cmp dword [rbp + 360], 4
	jne failed_18
	test rbx, rbx
	jz .received
	cmp word [rbp + 364], 1
	jne failed_20
	mov rdi, [rbp + 376]
	test rdi, rdi
	jz failed_21
	call close_cap
.received:
	cmp dword [rbp + 400], 0x61746164
	jne failed_18

	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN
	mov rdi, r15
	mov rsi, ENDPOINT_SHUTDOWN_SEND
	int 0x80
	test rax, rax
	jnz failed_11
	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN
	mov rdi, r15
	mov rsi, ENDPOINT_SHUTDOWN_SEND
	int 0x80
	test rax, rax
	jnz failed_11

	mov rax, LOCAL_ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT
	mov rdi, r15
	lea rsi, [rbp + 96]
	int 0x80
	test rax, rax
	jnz failed_12
	test word [rbp + 114], ENDPOINT_STATE_SEND_CLOSED
	jz failed_12

	mov rdi, r15
	call close_cap
	test rbx, rbx
	jnz .source_moved
	mov rdi, r13
	call close_cap
.source_moved:
	mov rdi, r12
	call close_cap

	xor rdi, rdi
	jmp exit

close_cap:
	mov rax, LOCAL_SYSCALL_CAP_CLOSE
	int 0x80
	test rax, rax
	jnz failed_7
	ret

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
failed_10: mov rdi, rax
	jmp exit
	jmp exit
failed_11: mov rdi, 11
	jmp exit
failed_12: mov rdi, 12
	jmp exit
failed_13: mov rdi, 13
	jmp exit
failed_14: mov rdi, 14
	jmp exit
failed_15: mov rdi, 15
	jmp exit
failed_16: mov rdi, 16
	jmp exit
failed_17: mov rdi, 17
	jmp exit
failed_18: mov rdi, 18
	jmp exit
failed_19: mov rdi, 19
	jmp exit
failed_20: mov rdi, 20
	jmp exit
failed_21: mov rdi, 21

exit:
	mov rax, LOCAL_SYSCALL_PROCESS_EXIT
	int 0x80
	ud2

align 8
receive_read_only:
	dd 116
	dw 1
	dw 0
	dq 0
	dq 0
	dq 0
	dd 4
	dw 1
	dw 0
	dd 88
	dd 112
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
	dq 0
	dw 0
	dw 0
	dd 0
	dd 0
